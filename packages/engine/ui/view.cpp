// SPDX-License-Identifier: Apache-2.0
#include "internal.h"
#include "node.h"
#include "state_init.h"
#include "renderer_features.h"
#include "style_values.h"
#include "tree_state.h"
#include <pixel.h>
#if GEA_CSS_BACKGROUND_IMAGES
#include <image.h>
#endif

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>
#include <cmath>
#include <cstdio>

#ifdef quad
#undef quad
#endif

#ifndef GEA_EMBEDDED_RENDER_HOT_SRAM
#define GEA_EMBEDDED_RENDER_HOT_SRAM 0
#endif

#if GEA_EMBEDDED_RENDER_HOT_SRAM
#define GEA_VIEW_HOT_SRAM_SECTION(name) __attribute__((noinline, noclone, section(".time_critical.gea_view." name)))
#else
#define GEA_VIEW_HOT_SRAM_SECTION(name)
#endif

namespace gea::embedded::ui {

class TextBackgroundClipScope {
	int previous_ = -1;
	bool active_ = false;
public:
	// background-clip: text (3), or the text half of border-area text (5).
	// `outside` records paint outside the text instead (an owner of -2 - id).
	TextBackgroundClipScope(const Node &node, int clip, bool outside = false) : active_(clip == 3 || clip == 5) {
		const int id = static_cast<int>(&node - Tree::instance().nodes());
		if (active_) previous_ = DisplayList::instance().setRecordingTextClipOwner(outside ? -2 - id : id);
	}
	~TextBackgroundClipScope() { if (active_) DisplayList::instance().setRecordingTextClipOwner(previous_); }
};

constexpr double kPi = 3.14159265358979323846;
constexpr float kPiF = 3.14159265358979323846f;
// Reciprocal constants so the per-corner transform math uses hardware FPU
// multiplies. The ESP32-S3 (Xtensa LX7) FPU has mul/add/sub but NO divide
// instruction, so `/ 1000.0f` lowered to a software __divsf3 call — measured
// as the dominant per-call cost of applyNodeTransform (12 software divides ×
// ~2300 calls/frame on the spinning css-3d-cube). `* kInv1000f` is a single
// hardware mul; sub-pixel accurate for screen coords (the values feeding this
// are integer permille/pixel quantities <= ~512).
constexpr float kInv1000f = 1.0f / 1000.0f;
constexpr float kInv1800f = 1.0f / 1800.0f;
// Number of constant-color strips a transformed (3D/perspective) linear gradient
// is sliced into (each strip is a FillQuad). Measured cheap on-device (~20ms for
// all of css-3d-cube's face strips combined — the frame cost was the full-screen
// background gradient, not these), so favor smoothness.
constexpr int kTransformedGradientSteps = 72;

uint8_t combineAlpha(uint8_t parentAlpha, uint8_t localAlpha)
{
	return static_cast<uint8_t>((static_cast<int>(parentAlpha) * static_cast<int>(localAlpha) + 127) / 255);
}

bool borderIsSameOpaqueSolidBackground(const Node &node, uint8_t parentAlpha)
{
	return !hasBorderRelief(node.computedStyle()) && node.computedStyle().has_bg &&
	       StyleValues::backgroundClip(node.computedStyle(), rstyle(node.computedStyle()).bg_image_layer_count - 1) == 0 &&
	       !styleHasBackgroundImage(node.computedStyle()) &&
	       node.computedStyle().bg_color == borderPaintColor(node.computedStyle(), 0) &&
	       combineAlpha(parentAlpha, node.computedStyle().bg_alpha) == combineAlpha(parentAlpha, borderPaintAlpha(node.computedStyle(), 0));
}

// Display commands carry int16 rects. A box past that range (see
// kMaxLayoutExtent) records the part inside it; no screen reaches beyond.
void saturateRect16(int &x, int &y, int &w, int &h)
{
	const int right = std::min(x + w, 32767), bottom = std::min(y + h, 32767);
	x = std::max(x, -32768);
	y = std::max(y, -32768);
	w = std::clamp(right - x, 0, 32767);
	h = std::clamp(bottom - y, 0, 32767);
}

void appendAlphaCommand(uint8_t alpha, int bx, int by, int bw, int bh)
{
	saturateRect16(bx, by, bw, bh);
	DisplayCommand *cmd = DisplayList::instance().append();
	if (!cmd) return;
	cmd->type = DisplayCommandType::SetAlpha;
	cmd->bx = bx; cmd->by = by; cmd->bw = bw; cmd->bh = bh;
	cmd->alpha.alpha = alpha;
	cmd->alpha.recordParentAlpha = alpha;
	cmd->alpha.nodeId = -1;
}

uint8_t interpolateAlpha(uint8_t from, uint8_t to, int permille)
{
	if (permille <= 0) return from;
	if (permille >= 1000) return to;
	return static_cast<uint8_t>((static_cast<int>(from) * (1000 - permille) + static_cast<int>(to) * permille + 500) / 1000);
}

int clampPermille(int value)
{
	if (value < 0) return 0;
	if (value > 1000) return 1000;
	return value;
}

int gradientToStop(const Node &node)
{
	const int toStop = rstyle(node.computedStyle()).bg_gradient_to_stop > 0 ? rstyle(node.computedStyle()).bg_gradient_to_stop : 1000;
	return std::max(1, toStop);
}

int stopRangePermille(int permille, int start, int end)
{
	if (permille <= start) return 0;
	if (permille >= end) return 1000;
	const int span = end - start;
	if (span <= 0) return 1000;
	return ((permille - start) * 1000 + span / 2) / span;
}

uint8_t gradientAlphaAt(const Node &node, int permille)
{
	permille = clampPermille(permille);
	const int toStop = gradientToStop(node);
	if (rstyle(node.computedStyle()).bg_gradient_has_mid && rstyle(node.computedStyle()).bg_gradient_mid_stop > 0 && rstyle(node.computedStyle()).bg_gradient_mid_stop < toStop) {
		const int stop = rstyle(node.computedStyle()).bg_gradient_mid_stop;
		if (permille <= stop)
			return interpolateAlpha(rstyle(node.computedStyle()).bg_gradient_from_alpha,
			                        rstyle(node.computedStyle()).bg_gradient_mid_alpha,
			                        stopRangePermille(permille, 0, stop));
		return interpolateAlpha(rstyle(node.computedStyle()).bg_gradient_mid_alpha,
		                        rstyle(node.computedStyle()).bg_gradient_to_alpha,
		                        stopRangePermille(permille, stop, toStop));
	}
	return interpolateAlpha(rstyle(node.computedStyle()).bg_gradient_from_alpha, rstyle(node.computedStyle()).bg_gradient_to_alpha, stopRangePermille(permille, 0, toStop));
}

void appendFillRectWithAlpha(int x, int y, int w, int h, style_color_t color, uint8_t alpha, uint8_t parentAlpha, int bx, int by, int bw, int bh)
{
	saturateRect16(x, y, w, h);
	saturateRect16(bx, by, bw, bh);
	const uint8_t effectiveAlpha = combineAlpha(parentAlpha, alpha);
	if (effectiveAlpha != parentAlpha) appendAlphaCommand(effectiveAlpha, bx, by, bw, bh);
	DisplayCommand *cmd = DisplayList::instance().append();
	if (cmd) {
		cmd->type = DisplayCommandType::FillRect;
		cmd->bx = bx; cmd->by = by; cmd->bw = bw; cmd->bh = bh;
		cmd->fill.x = x; cmd->fill.y = y;
		cmd->fill.w = w; cmd->fill.h = h;
		cmd->fill.color = color;
	}
	if (effectiveAlpha != parentAlpha) appendAlphaCommand(parentAlpha, bx, by, bw, bh);
}

void appendFillRectRaw(int x, int y, int w, int h, style_color_t color, int bx, int by, int bw, int bh)
{
	saturateRect16(x, y, w, h);
	saturateRect16(bx, by, bw, bh);
	DisplayCommand *cmd = DisplayList::instance().append();
	if (!cmd) return;
	cmd->type = DisplayCommandType::FillRect;
	cmd->bx = bx; cmd->by = by; cmd->bw = bw; cmd->bh = bh;
	cmd->fill.x = x; cmd->fill.y = y;
	cmd->fill.w = w; cmd->fill.h = h;
	cmd->fill.color = color;
}

void appendFillQuadWithAlpha(const int16_t *xs, const int16_t *ys, style_color_t color, uint8_t alpha, uint8_t parentAlpha,
                             int bx, int by, int bw, int bh,
                             int lx = 0, int ly = 0, int lw = 0, int lh = 0, uint8_t reprojectMode = 0)
{
	const uint8_t effectiveAlpha = combineAlpha(parentAlpha, alpha);
	if (effectiveAlpha != parentAlpha) appendAlphaCommand(effectiveAlpha, bx, by, bw, bh);
	DisplayCommand *cmd = DisplayList::instance().append();
	if (cmd) {
		cmd->type = DisplayCommandType::FillQuad;
		cmd->bx = bx;
		cmd->by = by;
		cmd->bw = bw;
		cmd->bh = bh;
		cmd->quad.x0 = xs[0]; cmd->quad.y0 = ys[0];
		cmd->quad.x1 = xs[1]; cmd->quad.y1 = ys[1];
		cmd->quad.x2 = xs[2]; cmd->quad.y2 = ys[2];
		cmd->quad.x3 = xs[3]; cmd->quad.y3 = ys[3];
		cmd->quad.lx = static_cast<int16_t>(lx); cmd->quad.ly = static_cast<int16_t>(ly);
		cmd->quad.lw = static_cast<int16_t>(lw); cmd->quad.lh = static_cast<int16_t>(lh);
		cmd->quad.aux = 0;
		cmd->quad.color = color;
		cmd->quad.reprojectMode = reprojectMode;
	}
	if (effectiveAlpha != parentAlpha) appendAlphaCommand(parentAlpha, bx, by, bw, bh);
}

void appendFillQuadRaw(const int16_t *xs, const int16_t *ys, style_color_t color, int bx, int by, int bw, int bh,
                       int lx = 0, int ly = 0, int lw = 0, int lh = 0, uint8_t reprojectMode = 0)
{
	DisplayCommand *cmd = DisplayList::instance().append();
	if (!cmd) return;
	cmd->type = DisplayCommandType::FillQuad;
	cmd->bx = bx;
	cmd->by = by;
	cmd->bw = bw;
	cmd->bh = bh;
	cmd->quad.x0 = xs[0]; cmd->quad.y0 = ys[0];
	cmd->quad.x1 = xs[1]; cmd->quad.y1 = ys[1];
	cmd->quad.x2 = xs[2]; cmd->quad.y2 = ys[2];
	cmd->quad.x3 = xs[3]; cmd->quad.y3 = ys[3];
	cmd->quad.lx = static_cast<int16_t>(lx); cmd->quad.ly = static_cast<int16_t>(ly);
	cmd->quad.lw = static_cast<int16_t>(lw); cmd->quad.lh = static_cast<int16_t>(lh);
	cmd->quad.aux = 0;
	cmd->quad.color = color;
	cmd->quad.reprojectMode = reprojectMode;
}

void appendFillQuadStrokeSegmentRaw(const int16_t *xs, const int16_t *ys, style_color_t color,
                                    int bx, int by, int bw, int bh,
                                    float localX0, float localY0, float localX1, float localY1, float strokeWidth)
{
	DisplayCommand *cmd = DisplayList::instance().append();
	if (!cmd) return;
	cmd->type = DisplayCommandType::FillQuad;
	cmd->bx = bx;
	cmd->by = by;
	cmd->bw = bw;
	cmd->bh = bh;
	cmd->quad.x0 = xs[0]; cmd->quad.y0 = ys[0];
	cmd->quad.x1 = xs[1]; cmd->quad.y1 = ys[1];
	cmd->quad.x2 = xs[2]; cmd->quad.y2 = ys[2];
	cmd->quad.x3 = xs[3]; cmd->quad.y3 = ys[3];
	cmd->quad.lx = static_cast<int16_t>(std::lroundf(localX0 * 8.0f));
	cmd->quad.ly = static_cast<int16_t>(std::lroundf(localY0 * 8.0f));
	cmd->quad.lw = static_cast<int16_t>(std::lroundf(localX1 * 8.0f));
	cmd->quad.lh = static_cast<int16_t>(std::lroundf(localY1 * 8.0f));
	cmd->quad.aux = static_cast<int16_t>(std::lroundf(strokeWidth * 8.0f));
	cmd->quad.color = color;
	cmd->quad.reprojectMode = 2;
}

void boundsFromCorners(const int16_t *xs, const int16_t *ys, int *x0, int *y0, int *x1, int *y1);

// background-blend-mode of `layer`. An element's layers blend as an isolated
// group, so a layer with none of the element's paint under it (its color or a
// lower layer) has a transparent backdrop and paints normally.
uint8_t backgroundLayerBlend(const Node &node, int layer)
{
#if GEA_CSS_BACKGROUND_BLEND
	// Every gradient record passes here, so the handle byte is checked before
	// the call into style.cpp; a node without the property pays one load.
	const auto &r = rstyle(node.computedStyle());
	if (!r.bg_blend) return 0;
	const int mode = StyleValues::backgroundBlendMode(node.computedStyle(), layer);
	if (!mode) return 0;
	bool backdrop = (node.computedStyle().has_bg && node.computedStyle().bg_alpha > 0) ||
	    (node.computedStyle().bg_fill == 1 && r.bg_gradient_layer > layer) ||
	    (r.bg_overlay_gradient && r.bg_overlay_gradient_layer > layer) ||
	    (r.bg_radial_gradient && r.bg_radial_gradient_layer > layer);
#if GEA_CSS_BACKGROUND_IMAGES
	// A lower image layer is a backdrop too.
	if (!backdrop && r.bg_image_list >= 0) {
		int count = 0;
		const auto *images = StyleValues::backgroundImageLayers(node.computedStyle(), count);
		for (int i = 0; i < count && !backdrop; ++i) backdrop = images[i].layer > layer && images[i].image >= 0;
	}
#endif
	return backdrop ? static_cast<uint8_t>(mode) : 0;
#else
	(void)node;
	(void)layer;
	return 0;
#endif
}

// background-blend-mode of an image layer whose replay blends with the
// canvas: only where its lower layers (or the colour, which takes the bottom
// layer's clip) paint all of its own painting area, since past them the canvas
// holds what is behind the element. A text-clipped layer replays inside the
// text mask, where the element's lower layers have painted.
uint8_t imageLayerBlend(const Node &node, int layer, int clip)
{
	if (clip == 5) return 0;
	const uint8_t mode = backgroundLayerBlend(node, layer);
	if (!mode) return 0;
	if (clip == 3) return mode;
	// border-box (0) holds padding-box (1) holds content-box (2), and holds
	// the border area (4); the border area and text hold only themselves.
	auto covers = [](int below, int above) { return below == above || (below <= 2 && above <= 2 && below <= above) || (below == 0 && above == 4); };
	const int count = rstyle(node.computedStyle()).bg_image_layer_count;
	for (int lower = layer + 1; lower < count; ++lower)
		if (covers(StyleValues::backgroundClip(node.computedStyle(), lower), clip)) return mode;
	const bool color = node.computedStyle().has_bg && node.computedStyle().bg_alpha == 255;
	return color && covers(StyleValues::backgroundClip(node.computedStyle(), count - 1), clip) ? mode : 0;
}

DisplayCommand *appendLinearGradientRectRaw(const Node &node, int x, int y, int w, int h,
                                 style_color_t fromColor, style_color_t midColor, style_color_t toColor,
                                 uint16_t midStop, uint16_t toStop, int16_t angle, uint8_t fromAlpha,
                                 uint8_t midAlpha, uint8_t toAlpha, uint8_t hasMid, uint8_t blend = 0, uint8_t space = 0)
{
	DisplayCommand *cmd = DisplayList::instance().append();
	if (!cmd) return nullptr;
	cmd->type = DisplayCommandType::FillLinearGradient;
	cmd->bx = x;
	cmd->by = y;
	cmd->bw = w;
	cmd->bh = h;
	cmd->gradient.x = x;
	cmd->gradient.y = y;
	cmd->gradient.w = w;
	cmd->gradient.h = h;
	cmd->gradient.tl = node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(0)];
	cmd->gradient.tr = node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(1)];
	cmd->gradient.br = node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(2)];
	cmd->gradient.bl = node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(3)];
	cmd->gradient.fromColor = fromColor;
	cmd->gradient.midColor = midColor;
	cmd->gradient.toColor = toColor;
	cmd->gradient.midStop = midStop;
	cmd->gradient.toStop = toStop > 0 ? toStop : 1000;
	cmd->gradient.angle = angle;
	cmd->gradient.fromAlpha = fromAlpha;
	cmd->gradient.midAlpha = midAlpha;
	cmd->gradient.toAlpha = toAlpha;
	cmd->gradient.hasMid = hasMid;
	cmd->gradient.blend = blend;
	cmd->gradient.space = space;
#if GEA_GRADIENT_BOUNDS_CLIP
	cmd->gradient.boundsClip = 0;
#endif
	return cmd;
}

DisplayCommand *appendLinearGradientRectRaw(const Node &node, int x, int y, int w, int h)
{
	return appendLinearGradientRectRaw(node,
	                            x,
	                            y,
	                            w,
	                            h,
	                            rstyle(node.computedStyle()).bg_gradient_from_color,
	                            rstyle(node.computedStyle()).bg_gradient_mid_color,
	                            rstyle(node.computedStyle()).bg_gradient_to_color,
	                            rstyle(node.computedStyle()).bg_gradient_mid_stop,
	                            rstyle(node.computedStyle()).bg_gradient_to_stop,
	                            rstyle(node.computedStyle()).bg_gradient_angle,
	                            rstyle(node.computedStyle()).bg_gradient_from_alpha,
	                            rstyle(node.computedStyle()).bg_gradient_mid_alpha,
	                            rstyle(node.computedStyle()).bg_gradient_to_alpha,
	                            rstyle(node.computedStyle()).bg_gradient_has_mid,
	                            backgroundLayerBlend(node, rstyle(node.computedStyle()).bg_gradient_layer),
	                            rstyle(node.computedStyle()).bg_gradient_space);
}

DisplayCommand *appendRadialGradientRectRaw(const Node &node, int x, int y, int w, int h)
{
	DisplayCommand *cmd = DisplayList::instance().append();
	if (!cmd) return nullptr;
	cmd->type = DisplayCommandType::FillRadialGradient;
	cmd->bx = x;
	cmd->by = y;
	cmd->bw = w;
	cmd->bh = h;
	cmd->radialGradient.x = x;
	cmd->radialGradient.y = y;
	cmd->radialGradient.w = w;
	cmd->radialGradient.h = h;
	cmd->radialGradient.tl = node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(0)];
	cmd->radialGradient.tr = node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(1)];
	cmd->radialGradient.br = node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(2)];
	cmd->radialGradient.bl = node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(3)];
	const auto &r = rstyle(node.computedStyle());
	cmd->radialGradient.cxPermille = r.bg_radial_gradient_cx;
	cmd->radialGradient.cyPermille = r.bg_radial_gradient_cy;
	cmd->radialGradient.rxPermille = r.bg_radial_gradient_rx;
	cmd->radialGradient.ryPermille = r.bg_radial_gradient_ry;
	cmd->radialGradient.fromColor = r.bg_radial_gradient_from_color;
	cmd->radialGradient.toColor = r.bg_radial_gradient_to_color;
	cmd->radialGradient.stopPermille = r.bg_radial_gradient_stop;
	cmd->radialGradient.fromPermille = r.bg_radial_gradient_from_stop;
	if ((r.bg_radial_gradient_units & kRadialGradientPxStops) && w > 0 && h > 0) {
		// Absolute stops (centi-px from the centre). The rasterizer measures in
		// permille of a radius relative to this box, so pick a radius R that
		// covers the stops and express both stops and radii against it. The
		// ellipse keeps its aspect; `circle` has equal radii in px.
		const double toPx = r.bg_radial_gradient_stop / 100.0, fromPx = r.bg_radial_gradient_from_stop / 100.0;
		const double aspect = (r.bg_radial_gradient_units & kRadialGradientCircle) || r.bg_radial_gradient_rx <= 0
		    ? 1.0 : (static_cast<double>(h) * r.bg_radial_gradient_ry) / (static_cast<double>(w) * r.bg_radial_gradient_rx);
		const double radius = std::max({toPx, static_cast<double>(w), static_cast<double>(h)});
		auto permille = [](double v) { return static_cast<int>(std::min(32767.0, std::max(1.0, v + 0.5))); };
		cmd->radialGradient.rxPermille = static_cast<int16_t>(permille(radius * 1000.0 / w));
		cmd->radialGradient.ryPermille = static_cast<int16_t>(permille(radius * aspect * 1000.0 / h));
		cmd->radialGradient.stopPermille = static_cast<uint16_t>(std::min(1000, permille(toPx * 1000.0 / radius)));
		cmd->radialGradient.fromPermille = static_cast<uint16_t>(std::min<int>(cmd->radialGradient.stopPermille - 1,
		    static_cast<int>(fromPx * 1000.0 / radius + 0.5)));
	}
	cmd->radialGradient.fromAlpha = rstyle(node.computedStyle()).bg_radial_gradient_from_alpha;
	cmd->radialGradient.toAlpha = rstyle(node.computedStyle()).bg_radial_gradient_to_alpha;
	cmd->radialGradient.blend = backgroundLayerBlend(node, rstyle(node.computedStyle()).bg_radial_gradient_layer);
	return cmd;
}

void appendDrawLineRaw(int x0, int y0, int x1, int y1, style_color_t color)
{
	DisplayCommand *cmd = DisplayList::instance().append();
	if (!cmd) return;
	cmd->type = DisplayCommandType::DrawLine;
	const int bx0 = std::min(x0, x1);
	const int by0 = std::min(y0, y1);
	const int bx1 = std::max(x0, x1);
	const int by1 = std::max(y0, y1);
	cmd->bx = bx0;
	cmd->by = by0;
	cmd->bw = bx1 - bx0 + 1;
	cmd->bh = by1 - by0 + 1;
	cmd->line.x0 = x0;
	cmd->line.y0 = y0;
	cmd->line.x1 = x1;
	cmd->line.y1 = y1;
	cmd->line.color = color;
}

void appendStrokeSegmentBandRaw(float x0, float y0, float x1, float y1, float width, style_color_t color,
                                float localX0 = 0.0f, float localY0 = 0.0f,
                                float localX1 = 0.0f, float localY1 = 0.0f,
                                bool reprojectable = false)
{
	// All-float with a single reciprocal (was double sqrt + 4 double divides per
	// band; called ~144x/frame for the cube's two rings). The Xtensa LX7 has no
	// hardware double and no divide, so this was a heavy chunk of the ring record.
	const float dx = x1 - x0;
	const float dy = y1 - y0;
	const float len2 = dx * dx + dy * dy;
	if (len2 < 1e-6f) return;
	const float inv = 1.0f / std::sqrt(len2);

	const float half = width * 0.5f;
	const float nx = -dy * half * inv;
	const float ny = dx * half * inv;
	const float ex = dx * 0.75f * inv;
	const float ey = dy * 0.75f * inv;
	int16_t xs[4] = {
	    static_cast<int16_t>(std::lroundf(x0 - ex + nx)),
	    static_cast<int16_t>(std::lroundf(x1 + ex + nx)),
	    static_cast<int16_t>(std::lroundf(x1 + ex - nx)),
	    static_cast<int16_t>(std::lroundf(x0 - ex - nx)),
	};
	int16_t ys[4] = {
	    static_cast<int16_t>(std::lroundf(y0 - ey + ny)),
	    static_cast<int16_t>(std::lroundf(y1 + ey + ny)),
	    static_cast<int16_t>(std::lroundf(y1 + ey - ny)),
	    static_cast<int16_t>(std::lroundf(y0 - ey - ny)),
	};
	int bx0, by0, bx1, by1;
	boundsFromCorners(xs, ys, &bx0, &by0, &bx1, &by1);
	if (reprojectable)
		appendFillQuadStrokeSegmentRaw(xs, ys, color, bx0, by0, bx1 - bx0 + 1, by1 - by0 + 1,
		                               localX0, localY0, localX1, localY1, width);
	else
		appendFillQuadRaw(xs, ys, color, bx0, by0, bx1 - bx0 + 1, by1 - by0 + 1);
}

bool gradientAlphaNearlyConstant(const Node &node)
{
	uint8_t minAlpha = std::min(rstyle(node.computedStyle()).bg_gradient_from_alpha, rstyle(node.computedStyle()).bg_gradient_to_alpha);
	uint8_t maxAlpha = std::max(rstyle(node.computedStyle()).bg_gradient_from_alpha, rstyle(node.computedStyle()).bg_gradient_to_alpha);
	if (rstyle(node.computedStyle()).bg_gradient_has_mid) {
		minAlpha = std::min(minAlpha, rstyle(node.computedStyle()).bg_gradient_mid_alpha);
		maxAlpha = std::max(maxAlpha, rstyle(node.computedStyle()).bg_gradient_mid_alpha);
	}
	return maxAlpha - minAlpha <= 8;
}

bool hasAnyRadius(const Node &node)
{
	return node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(0)] || node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(1)] ||
	       node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(2)] || node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(3)] ||
	       node.computedStyle().border_radius_percent[GEA_CSS_RADIUS_INDEX(0)] != kUnset ||
	       node.computedStyle().border_radius_percent[GEA_CSS_RADIUS_INDEX(1)] != kUnset ||
	       node.computedStyle().border_radius_percent[GEA_CSS_RADIUS_INDEX(2)] != kUnset ||
	       node.computedStyle().border_radius_percent[GEA_CSS_RADIUS_INDEX(3)] != kUnset;
}

bool hasAnyPercentRadius(const Node &node)
{
	return node.computedStyle().border_radius_percent[GEA_CSS_RADIUS_INDEX(0)] != kUnset ||
	       node.computedStyle().border_radius_percent[GEA_CSS_RADIUS_INDEX(1)] != kUnset ||
	       node.computedStyle().border_radius_percent[GEA_CSS_RADIUS_INDEX(2)] != kUnset ||
	       node.computedStyle().border_radius_percent[GEA_CSS_RADIUS_INDEX(3)] != kUnset;
}

int integerSqrt(int n)
{
	if (n <= 0) return 0;
	int x = n;
	int y = (x + 1) / 2;
	while (y < x) {
		x = y;
		y = (x + n / x) / 2;
	}
	return x;
}

int normalizedRadius(int radius, int maxRadius)
{
	if (radius < 0) return 0;
	return radius > maxRadius ? maxRadius : radius;
}

void roundedNodeRowSpan(const Node &node, int y, int *x0, int *x1)
{
	const int maxRadius = std::min(node.layout.width / 2, node.layout.height / 2);
	const int tl = normalizedRadius(node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(0)], maxRadius);
	const int tr = normalizedRadius(node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(1)], maxRadius);
	const int br = normalizedRadius(node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(2)], maxRadius);
	const int bl = normalizedRadius(node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(3)], maxRadius);
	if ((tl | tr | br | bl) == 0) return;

	const int left = node.layout.x;
	const int right = node.layout.x + node.layout.width - 1;
	const int top = node.layout.y;
	const int bottom = node.layout.y + node.layout.height - 1;
	int rowLeft = left;
	int rowRight = right;

	if (tl > 0 && y >= top && y <= top + tl) {
		const int dy = top + tl - y;
		const int dx = integerSqrt(tl * tl - dy * dy);
		rowLeft = std::max(rowLeft, left + tl - dx);
	}
	if (bl > 0 && y >= bottom - bl && y <= bottom) {
		const int dy = y - (bottom - bl);
		const int dx = integerSqrt(bl * bl - dy * dy);
		rowLeft = std::max(rowLeft, left + bl - dx);
	}
	if (tr > 0 && y >= top && y <= top + tr) {
		const int dy = top + tr - y;
		const int dx = integerSqrt(tr * tr - dy * dy);
		rowRight = std::min(rowRight, right - tr + dx);
	}
	if (br > 0 && y >= bottom - br && y <= bottom) {
		const int dy = y - (bottom - br);
		const int dx = integerSqrt(br * br - dy * dy);
		rowRight = std::min(rowRight, right - br + dx);
	}

	*x0 = std::max(*x0, rowLeft);
	*x1 = std::min(*x1, rowRight);
}

bool isFullyRoundedShape(const Node &node)
{
	if (hasAnyPercentRadius(node)) return false;
	if (std::abs(node.layout.width - node.layout.height) > 1) return false;
	const int halfMin = std::min(node.layout.width, node.layout.height) / 2;
	if (halfMin <= 0) return false;
	const int minRadius = std::max(1, halfMin - 1);
	return node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(0)] >= minRadius &&
	       node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(1)] >= minRadius &&
	       node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(2)] >= minRadius &&
	       node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(3)] >= minRadius;
}

void resolvedBorderRadii8(const Node &node, int16_t rx8[4], int16_t ry8[4])
{
	const double width = static_cast<double>(std::max(0, static_cast<int>(node.layout.width)));
	const double height = static_cast<double>(std::max(0, static_cast<int>(node.layout.height)));
	double rx[4]{};
	double ry[4]{};
	for (int i = 0; i < 4; i++) {
#if GEA_CSS_PERCENT_RADIUS
		if (node.computedStyle().border_radius_percent[GEA_CSS_RADIUS_INDEX(i)] != kUnset) {
			const double p = static_cast<double>(node.computedStyle().border_radius_percent[GEA_CSS_RADIUS_INDEX(i)]) / 1000.0;
			rx[i] = std::max(0.0, width * p);
			ry[i] = std::max(0.0, height * p);
		} else
#endif
		{
			const double r = static_cast<double>(std::max(0, static_cast<int>(node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(i)])));
			rx[i] = r;
			ry[i] = r;
		}
	}

	double scale = 1.0;
	const auto constrain = [&](double limit, double sum) {
		if (limit > 0.0 && sum > limit) scale = std::min(scale, limit / sum);
	};
	constrain(width, rx[0] + rx[1]);
	constrain(width, rx[3] + rx[2]);
	constrain(height, ry[0] + ry[3]);
	constrain(height, ry[1] + ry[2]);

	for (int i = 0; i < 4; i++) {
		rx8[i] = static_cast<int16_t>(std::max(0L, std::min(32767L, std::lround(rx[i] * scale * 8.0))));
		ry8[i] = static_cast<int16_t>(std::max(0L, std::min(32767L, std::lround(ry[i] * scale * 8.0))));
	}
}

bool resolvedCircularBorderRadii(const Node &node, int radii[4])
{
	int16_t rx8[4]{};
	int16_t ry8[4]{};
	resolvedBorderRadii8(node, rx8, ry8);
	for (int i = 0; i < 4; i++) {
		if (std::abs(static_cast<int>(rx8[i]) - static_cast<int>(ry8[i])) > 4) return false;
		const int radius8 = (static_cast<int>(rx8[i]) + static_cast<int>(ry8[i])) / 2;
		if (radius8 > std::min(node.layout.width, node.layout.height) * 4) return false;
		radii[i] = std::max(0, std::min(32767, (radius8 + 4) / 8));
	}
	return true;
}

void appendFillRoundedRectWithAlpha(const Node &node, uint8_t parentAlpha, const int *resolvedRadii = nullptr)
{
	const uint8_t effectiveAlpha = combineAlpha(parentAlpha, node.computedStyle().bg_alpha);
	if (effectiveAlpha != parentAlpha)
		appendAlphaCommand(effectiveAlpha, node.layout.x, node.layout.y, node.layout.width, node.layout.height);
	DisplayCommand *cmd = DisplayList::instance().append();
	if (cmd) {
		const int tl = resolvedRadii ? resolvedRadii[0] : node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(0)];
		const int tr = resolvedRadii ? resolvedRadii[1] : node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(1)];
		const int br = resolvedRadii ? resolvedRadii[2] : node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(2)];
		const int bl = resolvedRadii ? resolvedRadii[3] : node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(3)];
		cmd->type = DisplayCommandType::FillRoundedRect;
		cmd->bx = node.layout.x; cmd->by = node.layout.y; cmd->bw = node.layout.width; cmd->bh = node.layout.height;
		cmd->fillRoundedRect.x = node.layout.x; cmd->fillRoundedRect.y = node.layout.y;
		cmd->fillRoundedRect.w = node.layout.width; cmd->fillRoundedRect.h = node.layout.height;
		cmd->fillRoundedRect.tl = tl;
		cmd->fillRoundedRect.tr = tr;
		cmd->fillRoundedRect.br = br;
		cmd->fillRoundedRect.bl = bl;
		cmd->fillRoundedRect.color = node.computedStyle().bg_color;
	}
	if (effectiveAlpha != parentAlpha)
		appendAlphaCommand(parentAlpha, node.layout.x, node.layout.y, node.layout.width, node.layout.height);
}

bool appendResolvedCircularRoundedRectWithAlpha(const Node &node, uint8_t parentAlpha)
{
	int radii[4]{};
	if (!resolvedCircularBorderRadii(node, radii)) return false;
	appendFillRoundedRectWithAlpha(node, parentAlpha, radii);
	return true;
}

bool resolvedRadiiAreCircleLike(int w, int h, const int16_t rx8[4], const int16_t ry8[4])
{
	if (w <= 0 || h <= 0 || std::abs(w - h) > 1)
		return false;
	const int targetRx8 = w * 4;
	const int targetRy8 = h * 4;
	for (int i = 0; i < 4; i++) {
		if (std::abs(static_cast<int>(rx8[i]) - targetRx8) > 8)
			return false;
		if (std::abs(static_cast<int>(ry8[i]) - targetRy8) > 8)
			return false;
	}
	return true;
}

bool transformedCornersCircle(const int16_t xs[4], const int16_t ys[4], int *cx, int *cy, int *r)
{
	if (!cx || !cy || !r)
		return false;
	if (std::abs(static_cast<int>(xs[0]) - static_cast<int>(xs[3])) > 1 ||
	    std::abs(static_cast<int>(xs[1]) - static_cast<int>(xs[2])) > 1 ||
	    std::abs(static_cast<int>(ys[0]) - static_cast<int>(ys[1])) > 1 ||
	    std::abs(static_cast<int>(ys[3]) - static_cast<int>(ys[2])) > 1)
		return false;

	const float left = 0.5f * static_cast<float>(static_cast<int>(xs[0]) + static_cast<int>(xs[3]));
	const float right = 0.5f * static_cast<float>(static_cast<int>(xs[1]) + static_cast<int>(xs[2]));
	const float top = 0.5f * static_cast<float>(static_cast<int>(ys[0]) + static_cast<int>(ys[1]));
	const float bottom = 0.5f * static_cast<float>(static_cast<int>(ys[2]) + static_cast<int>(ys[3]));
	const float width = right - left;
	const float height = bottom - top;
	if (width <= 0.0f || height <= 0.0f || std::fabs(width - height) > 1.5f)
		return false;

	const int radius = static_cast<int>(std::lround(std::min(width, height) * 0.5f));
	if (radius <= 0)
		return false;
	*cx = static_cast<int>(std::lround((left + right) * 0.5f));
	*cy = static_cast<int>(std::lround((top + bottom) * 0.5f));
	*r = radius;
	return true;
}

void appendFillCircleWithAlpha(int cx, int cy, int r, gea::framework::graphics::pixel::native_t color, uint8_t effectiveAlpha, uint8_t parentAlpha)
{
	if (r <= 0)
		return;
	const int x = cx - r;
	const int y = cy - r;
	const int d = r * 2 + 1;
	if (effectiveAlpha != parentAlpha)
		appendAlphaCommand(effectiveAlpha, x, y, d, d);
	DisplayCommand *cmd = DisplayList::instance().append();
	if (cmd) {
		cmd->type = DisplayCommandType::FillCircle;
		cmd->bx = static_cast<int16_t>(x);
		cmd->by = static_cast<int16_t>(y);
		cmd->bw = static_cast<int16_t>(d);
		cmd->bh = static_cast<int16_t>(d);
		cmd->fillCircle.cx = static_cast<int16_t>(cx);
		cmd->fillCircle.cy = static_cast<int16_t>(cy);
		cmd->fillCircle.r = static_cast<int16_t>(r);
		cmd->fillCircle.color = color;
	}
	if (effectiveAlpha != parentAlpha)
		appendAlphaCommand(parentAlpha, x, y, d, d);
}

void appendStrokeWithAlpha(const Node &node, uint8_t parentAlpha, uint16_t color, uint8_t alpha)
{
	const uint8_t effectiveAlpha = combineAlpha(parentAlpha, alpha);
	if (effectiveAlpha != parentAlpha)
		appendAlphaCommand(effectiveAlpha, node.layout.x, node.layout.y, node.layout.width, node.layout.height);

	DisplayCommand *cmd = DisplayList::instance().append();
	if (cmd) {
		// Canvas::strokeRect is deliberately the fast one-pixel primitive. Route
		// wider square CSS borders through the width-aware rounded-rect rasterizer
		// with zero radii instead of silently collapsing border-width to 1px.
		if (hasAnyRadius(node) || uniformBorderWidth(node.computedStyle()) > 1) {
			cmd->type = DisplayCommandType::StrokeRoundedRect;
			cmd->strokeRoundedRect = {};
			cmd->bx = node.layout.x; cmd->by = node.layout.y; cmd->bw = node.layout.width; cmd->bh = node.layout.height;
			cmd->strokeRoundedRect.x = node.layout.x; cmd->strokeRoundedRect.y = node.layout.y;
			cmd->strokeRoundedRect.w = node.layout.width; cmd->strokeRoundedRect.h = node.layout.height;
			cmd->strokeRoundedRect.tl = node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(0)];
			cmd->strokeRoundedRect.tr = node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(1)];
			cmd->strokeRoundedRect.br = node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(2)];
			cmd->strokeRoundedRect.bl = node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(3)];
			cmd->strokeRoundedRect.lineWidth = uniformBorderWidth(node.computedStyle());
			resolvedBorderRadii8(node, cmd->strokeRoundedRect.rx8, cmd->strokeRoundedRect.ry8);
			cmd->strokeRoundedRect.cssRadii = hasAnyPercentRadius(node);
			for (int i = 0; i < 4; ++i)
				if (cmd->strokeRoundedRect.rx8[i] > std::min(node.layout.width, node.layout.height) * 4 ||
				    cmd->strokeRoundedRect.ry8[i] > std::min(node.layout.width, node.layout.height) * 4)
					cmd->strokeRoundedRect.cssRadii = 1;
			cmd->strokeRoundedRect.color = color;
		} else {
			cmd->type = DisplayCommandType::StrokeRect;
			cmd->bx = node.layout.x; cmd->by = node.layout.y; cmd->bw = node.layout.width; cmd->bh = node.layout.height;
			cmd->stroke.x = node.layout.x; cmd->stroke.y = node.layout.y;
			cmd->stroke.w = node.layout.width; cmd->stroke.h = node.layout.height;
			cmd->stroke.color = color;
		}
	}

	if (effectiveAlpha != parentAlpha)
		appendAlphaCommand(parentAlpha, node.layout.x, node.layout.y, node.layout.width, node.layout.height);
}

void appendStrokeWithAlpha(const Node &node, uint8_t parentAlpha)
{
	appendStrokeWithAlpha(node, parentAlpha, borderPaintColor(node.computedStyle(), 0), borderPaintAlpha(node.computedStyle(), 0));
}

void boundsFromCorners(const int16_t *xs, const int16_t *ys, int *x0, int *y0, int *x1, int *y1)
{
	*x0 = *x1 = xs[0];
	*y0 = *y1 = ys[0];
	for (int i = 1; i < 4; i++) {
		if (xs[i] < *x0) *x0 = xs[i];
		if (xs[i] > *x1) *x1 = xs[i];
		if (ys[i] < *y0) *y0 = ys[i];
		if (ys[i] > *y1) *y1 = ys[i];
	}
}

class ViewGeometry {
public:
	// float (single-precision) so the per-corner transform math runs on the
	// ESP32-S3 hardware FPU. double here is software-emulated and was ~60% of a
	// spinning css-3d-cube frame (619ms of dlist record). float is sub-pixel
	// accurate for screen coords (<= ~512px) through the short transform chain.
	struct Point3 {
		float x;
		float y;
		float z;
	};

	static int nodeIndex(const Node &node)
	{
		const Node *nodes = Tree::instance().nodes();
		const auto index = &node - nodes;
		return index >= 0 && index < Tree::instance().nodeCount() ? static_cast<int>(index) : -1;
	}

	// CSS Transforms applies to transformable boxes, which excludes non-replaced
	// inline-level boxes. The layout classifier also includes inline replaced
	// elements such as images, so retain those while excluding ordinary inline
	// wrappers and text nodes.
	static bool hasTransformableBox(const Node &node)
	{
		if (node.computedStyle().display == kDisplayNone) return false;
		if (node.type == NodeType::Text) return false;
		if (node.type == NodeType::Image) return true;
		return !LayoutEngine::isCssInlineLevelBox(node);
	}

	static bool nodeHasLocalTransform(const Node &node, bool usePrevious)
	{
		if (!GEA_CSS_TRANSFORMS) return false;
		if (usePrevious ? !node.render.previous_transformable_box : !hasTransformableBox(node)) return false;
		const RareStyle &rs = rstyle(node.computedStyle()); // one pool lookup, not 10
		const int rotate = usePrevious ? node.render.previous_transform_rotate : rs.transform_rotate;
		const int rotateX = usePrevious ? node.render.previous_transform_rotate_x : rs.transform_rotate_x;
		const int rotateY = usePrevious ? node.render.previous_transform_rotate_y : rs.transform_rotate_y;
		const int tx = usePrevious ? node.render.previous_transform_translate_x : composedTranslateX(rs);
		const int ty = usePrevious ? node.render.previous_transform_translate_y : composedTranslateY(rs);
		const int tz = usePrevious ? node.render.previous_transform_translate_z : composedTranslateZ(rs);
		const int txPercent = usePrevious ? node.render.previous_transform_translate_x_percent : composedTranslateXPercent(rs);
		const int tyPercent = usePrevious ? node.render.previous_transform_translate_y_percent : composedTranslateYPercent(rs);
		const int sx = usePrevious ? node.render.previous_transform_scale_x : rs.transform_scale_x;
		const int sy = usePrevious ? node.render.previous_transform_scale_y : rs.transform_scale_y;
		const int sz = usePrevious ? node.render.previous_transform_scale_z : rs.transform_scale_z;
		return (usePrevious ? hadIndividualLinearTransform(node.render) : hasIndividualLinearTransform(rs)) ||
		       (rotate % 3600) != 0 ||
		       (rotateX % 3600) != 0 ||
		       (rotateY % 3600) != 0 ||
		       tx != 0 ||
		       ty != 0 ||
		       tz != 0 ||
		       txPercent != 0 ||
		       tyPercent != 0 ||
		       sx != 1000 ||
		       sy != 1000 ||
		       sz != 1000;
	}

	// True iff any node carries a non-identity transform/perspective this frame
	// or last frame. Cached per refresh (keyed on refreshSerial): the DOM doesn't
	// change between refreshes, so one O(n) scan replaces the ancestor-chain walk
	// that hasTransformChain() would otherwise run for every node, every
	// recordBox. When no transform exists anywhere — the overwhelmingly common
	// case (e.g. tilt-breakout: no transforms at all) — the entire keyframe-3D
	// record path is bypassed at O(1).
	static bool GEA_VIEW_HOT_SRAM_SECTION("any_transform_present") anyTransformPresent()
	{
#if GEA_CSS_TRANSFORMS
		auto &state = treeState();
		if (state.transformScanSerial == state.refreshSerial) return state.transformPresent;
		// Durable no-transform cache: a transform-free tree stays transform-free until a
		// transform property is set, and both setStyle(transform) sites clear
		// transformScanValid. So a cached `false` holds across mid-refresh refreshSerial
		// bumps with no re-scan — eliminating the scan-per-phase that made the mode gate
		// regress. (A cached `true` is intentionally not held: re-scan per refreshSerial
		// so a transform removal is noticed.)
		if (state.transformScanValid && !state.transformPresent) return false;
		bool present = false;
		for (int i = 0; i < state.nodeCount; i++) {
			const Node &n = state.nodes[i];
			if (nodeHasLocalTransform(n, false) || nodeHasLocalTransform(n, true) ||
			    (hasTransformableBox(n) && rstyle(n.computedStyle()).perspective > 0) ||
			    (n.render.previous_transformable_box && n.render.previous_perspective > 0)) {
				present = true;
				break;
			}
		}
		state.transformPresent = present;
		state.transformScanSerial = state.refreshSerial;
		state.transformScanValid = true;
		return present;
#else
		return false;
#endif
	}

	static bool GEA_VIEW_HOT_SRAM_SECTION("has_transform_chain") hasTransformChain(const Node &node, bool usePrevious)
	{
		if (!anyTransformPresent()) return false;
		auto &state = treeState();
		for (int id = nodeIndex(node); id >= 0 && id < state.nodeCount; id = state.nodes[id].parent) {
			if (nodeHasLocalTransform(state.nodes[id], usePrevious)) return true;
			if (usePrevious ? !state.nodes[id].render.previous_transformable_box : !hasTransformableBox(state.nodes[id])) continue;
			const int perspective = usePrevious ? state.nodes[id].render.previous_perspective : rstyle(state.nodes[id].computedStyle()).perspective;
			if (perspective > 0) return true;
		}
		return false;
	}

	// Rotations take precomputed sin/cos (cached per node per frame by
	// nodeRotation) so applyNodeTransform doesn't re-evaluate software sin/cos
	// per corner per gradient strip — the dominant cost of rebuilding a
	// transformed subtree's display list each frame.
	static void rotateX(Point3 &p, float s, float c)
	{
		const float y = p.y * c - p.z * s;
		const float z = p.y * s + p.z * c;
		p.y = y;
		p.z = z;
	}

	static void rotateY(Point3 &p, float s, float c)
	{
		const float x = p.x * c + p.z * s;
		const float z = -p.x * s + p.z * c;
		p.x = x;
		p.z = z;
	}

	static void rotateZ(Point3 &p, float s, float c)
	{
		const float x = p.x * c - p.y * s;
		const float y = p.x * s + p.y * c;
		p.x = x;
		p.y = y;
	}

	// Full per-node affine transform for the current frame, precomputed once and
	// reused across every corner/strip projected through it.
	struct NodeTransformCache {
#if GEA_EMBEDDED_UI_STATE_DYNAMIC_INIT
		// Not inlined: the -1 node id would make the cache a .data object (see
		// state_init.h).
		__attribute__((noinline)) NodeTransformCache() {}
#endif
		int nodeId = -1;
		int x = 0, y = 0, w = 0, h = 0;
		float ox = 0.0f, oy = 0.0f;
		float transX = 0.0f, transY = 0.0f, transZ = 0.0f;
		float matrix[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
		bool prevValid = false;
		float pOx = 0.0f, pOy = 0.0f;
		float pTransX = 0.0f, pTransY = 0.0f, pTransZ = 0.0f;
		float previousMatrix[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
	};

#if GEA_EMBEDDED_RENDERER_TRANSFORMS
	struct AverageDepthCacheEntry {
		int nodeId = -1;
		int depth = 0;
	};

	struct CornerTransformCacheEntry {
		int nodeId = -1;
		int16_t xs[4]{};
		int16_t ys[4]{};
	};

#ifndef GEA_EMBEDDED_UI_TRANSFORM_CACHE_SLOTS
#define GEA_EMBEDDED_UI_TRANSFORM_CACHE_SLOTS 64
#endif
#ifndef GEA_EMBEDDED_UI_DEPTH_CACHE_SLOTS
#define GEA_EMBEDDED_UI_DEPTH_CACHE_SLOTS 64
#endif
#ifndef GEA_EMBEDDED_UI_CORNER_CACHE_SLOTS
#define GEA_EMBEDDED_UI_CORNER_CACHE_SLOTS 64
#endif
	static constexpr int kActiveTransformCacheSlots = GEA_EMBEDDED_UI_TRANSFORM_CACHE_SLOTS;
	static constexpr int kActiveDepthCacheSlots = GEA_EMBEDDED_UI_DEPTH_CACHE_SLOTS;
	static constexpr int kActiveCornerCacheSlots = GEA_EMBEDDED_UI_CORNER_CACHE_SLOTS;
	static_assert(kActiveTransformCacheSlots > 0);
	static_assert(kActiveDepthCacheSlots > 0);
	static_assert(kActiveCornerCacheSlots > 0);
	static_assert((kActiveTransformCacheSlots & (kActiveTransformCacheSlots - 1)) == 0);
	static_assert((kActiveDepthCacheSlots & (kActiveDepthCacheSlots - 1)) == 0);
	static_assert((kActiveCornerCacheSlots & (kActiveCornerCacheSlots - 1)) == 0);

	struct ActiveTransformCache {
#if GEA_EMBEDDED_UI_STATE_DYNAMIC_INIT
		// Not inlined: the all-ones serial would make the cache a .data object
		// (see state_init.h).
		__attribute__((noinline)) ActiveTransformCache() {}
#endif
		uint64_t serial = ~0ull;
		NodeTransformCache entries[kActiveTransformCacheSlots]{};
	};

	struct ActiveDepthCache {
		uint64_t serial = ~0ull;
		AverageDepthCacheEntry entries[kActiveDepthCacheSlots]{};
	};

	struct ActiveCornerCache {
		uint64_t serial = ~0ull;
		CornerTransformCacheEntry entries[kActiveCornerCacheSlots]{};
	};

	static void resetCache(NodeTransformCache *entries, int count)
	{
		for (int i = 0; i < count; i++) entries[i].nodeId = -1;
	}

	static void resetCache(AverageDepthCacheEntry *entries, int count)
	{
		for (int i = 0; i < count; i++) entries[i].nodeId = -1;
	}

	static void resetCache(CornerTransformCacheEntry *entries, int count)
	{
		for (int i = 0; i < count; i++) entries[i].nodeId = -1;
	}

#endif
	static Point3 applyLinear(const float *m, Point3 p)
	{
		return {m[0] * p.x + m[1] * p.y + m[2] * p.z,
		        m[3] * p.x + m[4] * p.y + m[5] * p.z,
		        m[6] * p.x + m[7] * p.y + m[8] * p.z};
	}

	static void fillLinear(float *m, int rx, int ry, int rz, int sx, int sy, int sz = 1000)
	{
		const float ax = rx * kPiF * kInv1800f, ay = ry * kPiF * kInv1800f, az = rz * kPiF * kInv1800f;
		const float sinX = sinf(ax), cosX = cosf(ax), sinY = sinf(ay), cosY = cosf(ay), sinZ = sinf(az), cosZ = cosf(az);
		for (int column = 0; column < 3; ++column) {
			Point3 basis{column == 0 ? sx * kInv1000f : 0.0f, column == 1 ? sy * kInv1000f : 0.0f, column == 2 ? sz * kInv1000f : 0.0f};
			rotateZ(basis, sinZ, cosZ); rotateY(basis, sinY, cosY); rotateX(basis, sinX, cosX);
			m[column] = basis.x; m[3 + column] = basis.y; m[6 + column] = basis.z;
		}
	}

	static Point3 listTranslation(Point3 shift, unsigned outerAxes, int rx, int ry, int rz)
	{
		Point3 inner{(outerAxes & 1) ? 0.0f : shift.x, (outerAxes & 2) ? 0.0f : shift.y, (outerAxes & 4) ? 0.0f : shift.z};
		float rotation[9]; fillLinear(rotation, rx, ry, rz, 1000, 1000);
		inner = applyLinear(rotation, inner);
		return {inner.x + ((outerAxes & 1) ? shift.x : 0.0f), inner.y + ((outerAxes & 2) ? shift.y : 0.0f), inner.z + ((outerAxes & 4) ? shift.z : 0.0f)};
	}

	// CSS order is individual translate, rotate, scale, then the transform list.
	// Left-multiply the list's linear map and offset once when filling the cache;
	// per-point projection then needs only one affine matrix application.
	static void composeIndividual(float *matrix, Point3 &shift, int angle, int axisX, int axisY, int axisZ,
	                              int sx, int sy, int sz, Point3 translation)
	{
		float x = static_cast<float>(axisX), y = static_cast<float>(axisY), z = static_cast<float>(axisZ);
		const float length = sqrtf(x*x + y*y + z*z);
		float r[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
		if (length > 0 && angle % 3600 != 0) {
			x /= length; y /= length; z /= length;
			const float a = angle * kPiF * kInv1800f, c = cosf(a), sine = sinf(a), t = 1 - c;
			r[0] = c+x*x*t; r[1] = x*y*t-z*sine; r[2] = x*z*t+y*sine;
			r[3] = y*x*t+z*sine; r[4] = c+y*y*t; r[5] = y*z*t-x*sine;
			r[6] = z*x*t-y*sine; r[7] = z*y*t+x*sine; r[8] = c+z*z*t;
		}
		for (int row = 0; row < 3; ++row) { r[row*3] *= sx*kInv1000f; r[row*3+1] *= sy*kInv1000f; r[row*3+2] *= sz*kInv1000f; }
		for (int column = 0; column < 3; ++column) {
			const auto v = applyLinear(r, {matrix[column], matrix[3+column], matrix[6+column]});
			matrix[column] = v.x; matrix[3+column] = v.y; matrix[6+column] = v.z;
		}
		shift = applyLinear(r, shift);
		shift.x += translation.x; shift.y += translation.y; shift.z += translation.z;
	}

	static void fillNodeTransform(NodeTransformCache &e, const Node &node, int id)
	{
		const RareStyle &r = rstyle(node.computedStyle());
		e.x = node.layout.x; e.y = node.layout.y; e.w = node.layout.width; e.h = node.layout.height;
		e.ox = e.x + resolveOriginOffset(r.transform_origin_x, e.w);
		e.oy = e.y + resolveOriginOffset(r.transform_origin_y, e.h);
		if (!hasTransformableBox(node)) {
			std::fill(std::begin(e.matrix), std::end(e.matrix), 0.0f);
			e.matrix[0] = e.matrix[4] = e.matrix[8] = 1.0f;
			e.transX = e.transY = e.transZ = 0.0f;
			e.prevValid = false; e.nodeId = id;
			return;
		}
		fillLinear(e.matrix, r.transform_rotate_x, r.transform_rotate_y, r.transform_rotate,
		           r.transform_scale_x, r.transform_scale_y, r.transform_scale_z);
		auto shift = listTranslation({r.transform_translate_x + e.w*r.transform_translate_x_percent*kInv1000f,
		    r.transform_translate_y + e.h*r.transform_translate_y_percent*kInv1000f, static_cast<float>(r.transform_translate_z)},
		    r.transform_translate_outer_axes, r.transform_rotate_x, r.transform_rotate_y, r.transform_rotate);
		composeIndividual(e.matrix, shift, r.rotate_angle, r.rotate_axis_x, r.rotate_axis_y, r.rotate_axis_z,
		    r.scale_x, r.scale_y, r.scale_z,
		    {r.translate_x + e.w*r.translate_x_percent*kInv1000f, r.translate_y + e.h*r.translate_y_percent*kInv1000f, static_cast<float>(r.translate_z)});
		e.transX = shift.x; e.transY = shift.y; e.transZ = shift.z;
		e.prevValid = false; e.nodeId = id;
	}

	static void fillNodeTransformPrev(NodeTransformCache &e, const Node &node)
	{
		const auto &r = node.render;
		if (!r.previous_transformable_box) {
			e.pOx = e.pOy = e.pTransX = e.pTransY = e.pTransZ = 0.0f;
			std::fill(std::begin(e.previousMatrix), std::end(e.previousMatrix), 0.0f);
			e.previousMatrix[0] = e.previousMatrix[4] = e.previousMatrix[8] = 1.0f;
			return;
		}
		const float w = node.layout.previous_width, h = node.layout.previous_height;
		e.pOx = node.layout.previous_x + resolveOriginOffset(r.previous_transform_origin_x, w);
		e.pOy = node.layout.previous_y + resolveOriginOffset(r.previous_transform_origin_y, h);
		fillLinear(e.previousMatrix, r.previous_transform_rotate_x, r.previous_transform_rotate_y, r.previous_transform_rotate,
		    r.previous_transform_scale_x, r.previous_transform_scale_y, r.previous_transform_scale_z);
		auto shift = listTranslation({r.previous_transform_translate_x - r.previous_translate_x + w*(r.previous_transform_translate_x_percent-r.previous_translate_x_percent)*kInv1000f,
		    r.previous_transform_translate_y - r.previous_translate_y + h*(r.previous_transform_translate_y_percent-r.previous_translate_y_percent)*kInv1000f,
		    static_cast<float>(r.previous_transform_translate_z-r.previous_translate_z)}, r.previous_transform_translate_outer_axes,
		    r.previous_transform_rotate_x, r.previous_transform_rotate_y, r.previous_transform_rotate);
		composeIndividual(e.previousMatrix, shift, r.previous_rotate_angle, r.previous_rotate_axis_x, r.previous_rotate_axis_y, r.previous_rotate_axis_z,
		    r.previous_scale_x, r.previous_scale_y, r.previous_scale_z,
		    {r.previous_translate_x + w*r.previous_translate_x_percent*kInv1000f, r.previous_translate_y + h*r.previous_translate_y_percent*kInv1000f, static_cast<float>(r.previous_translate_z)});
		e.pTransX = shift.x; e.pTransY = shift.y; e.pTransZ = shift.z;
	}

	static NodeTransformCache *cachedNodeTransform(const Node &node)
	{
#if GEA_EMBEDDED_RENDERER_TRANSFORMS
		static ActiveTransformCache cache;
		const int id = nodeIndex(node);
		if (id < 0) return nullptr;
		const uint64_t serial = treeState().refreshSerial;
		if (cache.serial != serial) {
			resetCache(cache.entries, kActiveTransformCacheSlots);
			cache.serial = serial;
		}
		NodeTransformCache &e = cache.entries[id & (kActiveTransformCacheSlots - 1)];
		// The cache was reset above on a serial change, and the STYLE half of a
		// transform is fixed within a refresh serial (the serial bumps whenever the
		// tree re-records / a style mutates). So a matching id lets us skip the
		// per-call nodeTransformMatches style comparison (an rstyle() pool lookup + 16
		// field compares against the scattered RareStyle entry) that the reproject
		// otherwise pays ~72x/frame (12 commands x ~6 ancestors) — the dominant
		// residual reproject cost vs spine's inline-ComputedStyle reads.
		//
		// The LAYOUT half is not covered by that argument: transform-origin and
		// percentage translate are resolved against the node's own box, and layout can
		// change without bumping the refresh serial (layout runs inside a refresh, and
		// callers such as hit-testing read geometry between refreshes). A stale ox/oy/
		// transX/transY silently projects the current rect through the PREVIOUS box's
		// coefficients — e.g. translate(-50%,-50%) of a 480x16 button still shifting by
		// (-240,-8) after the button became 47x47, so hit-testing answered for a rect
		// that is nowhere on screen. Four int compares against fields the caller has
		// already touched (node.layout is hot) is cheap next to the deque probe, and it
		// keeps the fast path honest.
		if (e.nodeId == id) {
			if (e.x == node.layout.x && e.y == node.layout.y &&
			    e.w == node.layout.width && e.h == node.layout.height)
				return &e;
			fillNodeTransform(e, node, id);
			return &e;
		}
		if (e.nodeId != -1) return nullptr;
		fillNodeTransform(e, node, id);
		return &e;
#else
		(void)node;
		return nullptr;
#endif
	}

	// Current-frame transform coefficients for a node, computed once per refresh
	// and reused across every corner/strip projected through it.
	// transformRectCorners runs 4 corners x N strips per node (e.g. 4x72 for a
	// gradient face), and EACH applyNodeTransform previously recomputed the origin/
	// scale/translate (6 software __divsf3 — the ESP32-S3 FPU has no divide) plus 3
	// software sin/cos. That per-call arithmetic was the dominant cost of rebuilding
	// a transformed subtree's display list (measured ~38ms / ~2300 calls per spinning
	// css-3d-cube frame). Precomputing it per node collapses the hot path to ~12
	// hardware FPU mul/adds + a cache lookup. Keyed on refreshSerial: the transform
	// is fixed within a refresh, and the serial bumps when the tree re-records (the
	// animating cube each frame). Only the current frame is cached; the colder
	// previous-frame (dirty-bounds) path computes directly.
#if GEA_EMBEDDED_RENDERER_TRANSFORMS
	static const NodeTransformCache &nodeTransform(const Node &node)
	{
		if (NodeTransformCache *e = cachedNodeTransform(node)) return *e;
		static NodeTransformCache fallback;
		fillNodeTransform(fallback, node, nodeIndex(node));
		return fallback;
	}

#else
	static NodeTransformCache nodeTransform(const Node &node)
	{
		NodeTransformCache value;
		fillNodeTransform(value, node, nodeIndex(node));
		return value;
	}
#endif

	// Pure hardware-FPU application of precomputed transform coefficients to a
	// point — no cache lookup, no divides, no trig. transformRectCorners hoists
	// the per-node cache lookup out of its 4-corner loop and calls this directly.
	static void applyCachedTransform(const NodeTransformCache &t, Point3 &p)
	{
		p.x -= t.ox; p.y -= t.oy;
		p = applyLinear(t.matrix, p);
		p.x += t.transX + t.ox; p.y += t.transY + t.oy; p.z += t.transZ;
	}

	// Facing of a plane within its own CSS 3D rendering context.
	static bool backFacing(const Node &node)
	{
#if GEA_CSS_TRANSFORMS
		auto &state = treeState();
		Point3 normal{0, 0, 1};
		float offset = 0;
		for (int id = nodeIndex(node); id >= 0 && id < state.nodeCount;) {
			const auto &t = nodeTransform(state.nodes[id]);
			const float *m = t.matrix;
			const float cofactors[9] = {
			    m[4]*m[8]-m[5]*m[7], m[5]*m[6]-m[3]*m[8], m[3]*m[7]-m[4]*m[6],
			    m[2]*m[7]-m[1]*m[8], m[0]*m[8]-m[2]*m[6], m[1]*m[6]-m[0]*m[7],
			    m[1]*m[5]-m[2]*m[4], m[2]*m[3]-m[0]*m[5], m[0]*m[4]-m[1]*m[3]};
			const float determinant = m[0]*cofactors[0] + m[1]*cofactors[1] + m[2]*cofactors[2];
			if (determinant == 0) return true;
			offset += normal.x*t.ox + normal.y*t.oy;
			normal = applyLinear(cofactors, normal);
			normal.x /= determinant; normal.y /= determinant; normal.z /= determinant;
			offset -= normal.x*(t.transX+t.ox) + normal.y*(t.transY+t.oy) + normal.z*t.transZ;
			id = state.nodes[id].parent;
			if (id < 0 || id >= state.nodeCount) break;
			const auto &parent = state.nodes[id];
			const auto &rare = rstyle(parent.computedStyle());
			if (hasTransformableBox(parent) && rare.perspective > 0) {
				const float ox = parent.layout.x + resolveOriginOffset(rare.perspective_origin_x, parent.layout.width);
				const float oy = parent.layout.y + resolveOriginOffset(rare.perspective_origin_y, parent.layout.height);
				normal.z += (offset + normal.x * ox + normal.y * oy) / rare.perspective;
			}
			if (!hasTransformableBox(parent) || !preserves3D(parent.computedStyle())) break;
		}
		return normal.z < -0.00001f;
#else
		(void)node;
		return false;
#endif
	}

	// Previous-frame analogue of applyCachedTransform — pure-FPU application of the
	// lazily-cached previous-frame coefficients. Identical math to applyNodeTransform's
	// usePrevious branch, so the projected corner is bit-identical (no visual change).
	static void applyCachedTransformPrev(const NodeTransformCache &t, Point3 &p)
	{
		p.x -= t.pOx; p.y -= t.pOy;
		p = applyLinear(t.previousMatrix, p);
		p.x += t.pTransX + t.pOx; p.y += t.pTransY + t.pOy; p.z += t.pTransZ;
	}

	// Gather the ancestor chain's cached transform coefficients for the current
	// frame, leaf-first. Returns the chain length, or -1 if it exceeds `cap` (the
	// caller then falls back to the per-ancestor walk). Hoisting this out of a
	// multi-point projection loop turns N points x chain cache-lookups into one
	// chain gather + pure-FPU application per point.
	static constexpr int kMaxChainDepth = 64;  // DOM nesting is shallow; far beyond any real tree
	// A box whose parent does not preserve 3D is flattened into its parent's
	// plane (CSS Transforms 2, 6.1): its points lose their z before the
	// parent's transform applies. The chain marks that with a null entry.
	// Flattening at and above the perspective node stays with applyPerspective,
	// which projects after the whole chain.
	static bool flattensIntoParent(int id, int perspectiveNode, bool &abovePerspective)
	{
		auto &state = treeState();
		if (id == perspectiveNode) abovePerspective = true;
		if (abovePerspective) return false;
		const int parent = state.nodes[id].parent;
		if (parent < 0 || parent >= state.nodeCount || parent == perspectiveNode) return false;
		const Node &p = state.nodes[parent];
		return !(hasTransformableBox(p) && preserves3D(p.computedStyle()));
	}
	static void applyChainEntry(const NodeTransformCache *entry, Point3 &p)
	{
		if (entry) applyCachedTransform(*entry, p);
		else p.z = 0;
	}
	static void applyChainEntryPrev(const NodeTransformCache *entry, Point3 &p)
	{
		if (entry) applyCachedTransformPrev(*entry, p);
		else p.z = 0;
	}
	static int GEA_VIEW_HOT_SRAM_SECTION("gather_transform_chain") gatherTransformChain(const Node &node, const NodeTransformCache **chain)
	{
		auto &state = treeState();
		int depth = 0;
		const int perspectiveNode = nearestPerspectiveNode(node, false);
		bool abovePerspective = false;
		for (int id = nodeIndex(node); id >= 0 && id < state.nodeCount; id = state.nodes[id].parent) {
			if (depth + 1 >= kMaxChainDepth) return -1;
			NodeTransformCache *entry = cachedNodeTransform(state.nodes[id]);
			if (!entry) return -1;
			chain[depth++] = entry;
			if (flattensIntoParent(id, perspectiveNode, abovePerspective)) chain[depth++] = nullptr;
		}
		return depth;
	}

	// Previous-frame analogue of gatherTransformChain: gathers the same ancestor
	// chain, lazily filling each node's previous-frame coefficients on first access.
	// The dirty-bounds pass projects previous-frame corners through this so the
	// previous-frame projection is O(nodes) cached pure-FPU — matching the current
	// frame — instead of re-walking + recomputing 6 software trig per corner.
	static int gatherTransformChainPrev(const Node &node, const NodeTransformCache **chain)
	{
		auto &state = treeState();
		int depth = 0;
		const int perspectiveNode = nearestPerspectiveNode(node, true);
		bool abovePerspective = false;
		for (int id = nodeIndex(node); id >= 0 && id < state.nodeCount; id = state.nodes[id].parent) {
			if (depth + 1 >= kMaxChainDepth) return -1;
			NodeTransformCache *entry = cachedNodeTransform(state.nodes[id]);
			if (!entry) return -1;
			if (!entry->prevValid) {
				fillNodeTransformPrev(*entry, state.nodes[id]);
				entry->prevValid = true;
			}
			chain[depth++] = entry;
			if (flattensIntoParent(id, perspectiveNode, abovePerspective)) chain[depth++] = nullptr;
		}
		return depth;
	}

	static void applyNodeTransform(const Node &node, bool usePrevious, Point3 &p)
	{
		// Hot path (current frame): use the per-node precomputed coefficients so
		// the projection is pure hardware-FPU mul/add — no software divides, no
		// int->float conversions, no per-call trig.
		if (!usePrevious) {
			applyCachedTransform(nodeTransform(node), p);
			return;
		}

		NodeTransformCache previous;
		fillNodeTransformPrev(previous, node);
		applyCachedTransformPrev(previous, p);
	}

	static int nearestPerspectiveNode(const Node &node, bool usePrevious)
	{
		if (!anyTransformPresent()) return -1;
		auto &state = treeState();
		for (int id = nodeIndex(node); id >= 0 && id < state.nodeCount; id = state.nodes[id].parent) {
			if (usePrevious ? !state.nodes[id].render.previous_transformable_box : !hasTransformableBox(state.nodes[id])) continue;
			const int perspective = usePrevious ? state.nodes[id].render.previous_perspective : rstyle(state.nodes[id].computedStyle()).perspective;
			if (perspective > 0) return id;
		}
		return -1;
	}

	static void applyPerspective(int perspectiveNode, bool usePrevious, Point3 &p)
	{
		if (perspectiveNode < 0) return;
		const Node &node = treeState().nodes[perspectiveNode];
		const int x = usePrevious ? node.layout.previous_x : node.layout.x;
		const int y = usePrevious ? node.layout.previous_y : node.layout.y;
		const int w = usePrevious ? node.layout.previous_width : node.layout.width;
		const int h = usePrevious ? node.layout.previous_height : node.layout.height;
		const RareStyle &rs = rstyle(node.computedStyle()); // one pool lookup, not 3
		const int perspective = usePrevious ? node.render.previous_perspective : rs.perspective;
		const int originX = usePrevious ? node.render.previous_perspective_origin_x : rs.perspective_origin_x;
		const int originY = usePrevious ? node.render.previous_perspective_origin_y : rs.perspective_origin_y;
		if (perspective <= 0) return;
		const float poX = static_cast<float>(x) + resolveOriginOffset(originX, w);
		const float poY = static_cast<float>(y) + resolveOriginOffset(originY, h);
		float scale = static_cast<float>(perspective) / (static_cast<float>(perspective) - p.z);
		if (!std::isfinite(scale)) scale = 1.0f;
		if (scale < 0.05f) scale = 0.05f;
		if (scale > 8.0f) scale = 8.0f;
		p.x = poX + (p.x - poX) * scale;
		p.y = poY + (p.y - poY) * scale;
	}

	// Optional xs8/ys8 receive the same corners in 1/8-px fixed point (sub-pixel),
	// so adjacent faces' shared edges coincide and the rasterizer tiles them
	// watertight instead of cracking at int16 round-to-nearest straddles. Clamped to
	// int16 range (off-screen corners are clipped by the rasterizer regardless).
	static void GEA_VIEW_HOT_SRAM_SECTION("transform_rect_corners") transformRectCorners(const Node &node, bool usePrevious, int x, int y, int w, int h, int16_t *xs, int16_t *ys,
	                                 int16_t *xs8 = nullptr, int16_t *ys8 = nullptr)
	{
		Point3 points[4] = {
		    {(float)x, (float)y, 0.0f},
		    {(float)(x + w), (float)y, 0.0f},
		    {(float)(x + w), (float)(y + h), 0.0f},
		    {(float)x, (float)(y + h), 0.0f},
		};
		auto fx8 = [](float v) -> int16_t {
			long s = std::lroundf(v * 8.0f);
			return (int16_t)(s < -32768 ? -32768 : (s > 32767 ? 32767 : s));
		};
		// No transform or perspective anywhere up the chain: every ancestor's
		// coefficients are the identity about its origin, which returns integer
		// corners exactly. Skip gathering them -- a cache probe and coefficient
		// fill per ancestor, ~80 us for a 6-deep chain on the ESP32-S31, paid by
		// every untransformed image and text box re-recorded while anything else
		// on screen animates a transform.
		if (!hasTransformChain(node, usePrevious)) {
			for (int i = 0; i < 4; i++) {
				xs[i] = (int16_t)std::lroundf(points[i].x);
				ys[i] = (int16_t)std::lroundf(points[i].y);
				if (xs8) { xs8[i] = fx8(points[i].x); ys8[i] = fx8(points[i].y); }
			}
			return;
		}
		auto &state = treeState();
		const int perspectiveNode = nearestPerspectiveNode(node, usePrevious);
		const NodeTransformCache *chain[kMaxChainDepth];
		// Both frames now gather the chain ONCE and apply pure-FPU cached coefficients
		// to all 4 corners. The previous-frame path (dirty-bounds collection) used to
		// re-walk the ancestor chain and recompute 6 software trig PER CORNER — the
		// dominant cost of the css-3d-cube dirty pass (~280 applyNodeTransform calls/
		// frame). It now matches the current frame: O(nodes) cached, O(1) per corner.
		const int depth = usePrevious ? gatherTransformChainPrev(node, chain) : gatherTransformChain(node, chain);
		if (depth >= 0) {
			// Apply the gathered chain to all 4 corners with pure FPU math — the
			// cache lookup happened once during the gather, not per corner.
			for (int i = 0; i < 4; i++) {
				for (int k = 0; k < depth; k++) {
					if (usePrevious)
						applyChainEntryPrev(chain[k], points[i]);
					else
						applyChainEntry(chain[k], points[i]);
				}
				applyPerspective(perspectiveNode, usePrevious, points[i]);
				xs[i] = (int16_t)std::lroundf(points[i].x);
				ys[i] = (int16_t)std::lroundf(points[i].y);
				if (xs8) { xs8[i] = fx8(points[i].x); ys8[i] = fx8(points[i].y); }
			}
			return;
		}
		// Pathologically deep chain (gather returned -1): per-corner walk fallback.
		for (int i = 0; i < 4; i++) {
			for (int id = nodeIndex(node); id >= 0 && id < state.nodeCount; id = state.nodes[id].parent)
				applyNodeTransform(state.nodes[id], usePrevious, points[i]);
			applyPerspective(perspectiveNode, usePrevious, points[i]);
			xs[i] = (int16_t)std::lroundf(points[i].x);
			ys[i] = (int16_t)std::lroundf(points[i].y);
			if (xs8) { xs8[i] = fx8(points[i].x); ys8[i] = fx8(points[i].y); }
		}
	}

	static void transformPoint(const Node &node, bool usePrevious, float x, float y, float z, int16_t *outX, int16_t *outY)
	{
		Point3 point{x, y, z};
		auto &state = treeState();
		const int perspectiveNode = nearestPerspectiveNode(node, usePrevious);
		bool abovePerspective = false;
		for (int id = nodeIndex(node); id >= 0 && id < state.nodeCount; id = state.nodes[id].parent) {
			applyNodeTransform(state.nodes[id], usePrevious, point);
			if (flattensIntoParent(id, perspectiveNode, abovePerspective)) point.z = 0;
		}
		applyPerspective(perspectiveNode, usePrevious, point);
		*outX = static_cast<int16_t>(std::lroundf(point.x));
		*outY = static_cast<int16_t>(std::lroundf(point.y));
	}

	// Prepared projector for plotting MANY points through one node's transform
	// (e.g. an ellipse-stroke ring's ~60 segment vertices). Gathers the ancestor
	// chain's cached coefficients ONCE; each projectPoint is then pure FPU math
	// instead of re-walking the chain + cache lookup per point (current frame only).
	struct ChainProjector {
		const NodeTransformCache *chain[kMaxChainDepth];
		int depth = -1;          // -1 => chain too deep, fall back to per-point walk
		int perspectiveNode = -1;
		const Node *node = nullptr;
	};
	static ChainProjector GEA_VIEW_HOT_SRAM_SECTION("prepare_projector") prepareProjector(const Node &node)
	{
		ChainProjector pr;
		pr.node = &node;
		pr.perspectiveNode = nearestPerspectiveNode(node, false);
		pr.depth = gatherTransformChain(node, pr.chain);
		return pr;
	}
	static void GEA_VIEW_HOT_SRAM_SECTION("project_point") projectPoint(const ChainProjector &pr, float x, float y, float z, int16_t *outX, int16_t *outY)
	{
		const auto p = projectPoint(pr, x, y, z);
		*outX = static_cast<int16_t>(std::lroundf(p.x));
		*outY = static_cast<int16_t>(std::lroundf(p.y));
	}
	static Point3 projectPoint(const ChainProjector &pr, float x, float y, float z)
	{
		Point3 p{x, y, z};
		if (pr.depth >= 0) {
			for (int k = 0; k < pr.depth; k++) applyChainEntry(pr.chain[k], p);
		} else {
			auto &state = treeState();
			for (int id = nodeIndex(*pr.node); id >= 0 && id < state.nodeCount; id = state.nodes[id].parent)
				applyNodeTransform(state.nodes[id], false, p);
		}
		applyPerspective(pr.perspectiveNode, false, p);
		return p;
	}

	static int GEA_VIEW_HOT_SRAM_SECTION("average_depth_compute") averageDepthCompute(const Node &node, bool usePrevious)
	{
		const int x = usePrevious ? node.layout.previous_x : node.layout.x;
		const int y = usePrevious ? node.layout.previous_y : node.layout.y;
		const int w = usePrevious ? node.layout.previous_width : node.layout.width;
		const int h = usePrevious ? node.layout.previous_height : node.layout.height;
		const float fx = static_cast<float>(x), fy = static_cast<float>(y);
		const float fw = static_cast<float>(w), fh = static_cast<float>(h);
		Point3 points[5] = {
		    {fx, fy, 0.0f},
		    {fx + fw, fy, 0.0f},
		    {fx + fw, fy + fh, 0.0f},
		    {fx, fy + fh, 0.0f},
		    {fx + fw * 0.5f, fy + fh * 0.5f, 0.0f},
		};
		// Gather the ancestor chain once and apply to all 5 depth-probe points with
		// pure FPU math (same hoist as transformRectCorners). This is the z-sort's
		// hot path — without it each point re-did a cache lookup per ancestor.
		const NodeTransformCache *chain[kMaxChainDepth];
		const int depth = usePrevious ? gatherTransformChainPrev(node, chain) : gatherTransformChain(node, chain);
		if (depth >= 0) {
			for (int i = 0; i < 5; i++)
				for (int k = 0; k < depth; k++) {
					if (usePrevious)
						applyChainEntryPrev(chain[k], points[i]);
					else
						applyChainEntry(chain[k], points[i]);
				}
		} else {
			auto &state = treeState();
			for (int i = 0; i < 5; i++)
				for (int id = nodeIndex(node); id >= 0 && id < state.nodeCount; id = state.nodes[id].parent)
					applyNodeTransform(state.nodes[id], usePrevious, points[i]);
		}
		float sum = 0.0f;
		for (const Point3 &p : points) sum += p.z;
		return static_cast<int>(std::lroundf(sum * 10.0f / 5.0f));
	}

	// Painter's-depth for the current frame, cached per node per refresh. The
	// child z-sort's subtreeDepth() recurses every subtree at every tree level, so
	// without this each node's 5-projection depth was recomputed many times per
	// frame (the dominant ~16ms 'sort' cost on css-3d-cube). The previous-frame
	// path isn't cached (cold, used only for dirty bounds).
	static int GEA_VIEW_HOT_SRAM_SECTION("average_depth") averageDepth(const Node &node, bool usePrevious)
	{
#if GEA_EMBEDDED_RENDERER_TRANSFORMS
		if (usePrevious) return averageDepthCompute(node, true);
		static ActiveDepthCache cache;
		const int id = nodeIndex(node);
		const uint64_t serial = treeState().refreshSerial;
		if (cache.serial != serial) {
			resetCache(cache.entries, kActiveDepthCacheSlots);
			cache.serial = serial;
		}
		if (id >= 0) {
			AverageDepthCacheEntry &e = cache.entries[id & (kActiveDepthCacheSlots - 1)];
			if (e.nodeId == id) return e.depth;
			if (e.nodeId != -1) return averageDepthCompute(node, false);
			const int d = averageDepthCompute(node, false);
			e.depth = d;
			e.nodeId = id;
			return d;
		}
		return averageDepthCompute(node, false);
#else
		return averageDepthCompute(node, usePrevious);
#endif
	}

	// The node's four projected screen-space corners for the current frame, cached
	// per node per refresh. recordBox projects the same node rect for its bounds
	// AND its fill quad, and nodeOverlapsClip projects it a third time — caching
	// collapses those (and the dirty pass's current-frame half) to one projection.
	static void GEA_VIEW_HOT_SRAM_SECTION("transform_corners") transformCorners(const Node &node, bool usePrevious, int16_t *xs, int16_t *ys)
	{
#if GEA_EMBEDDED_RENDERER_TRANSFORMS
		if (usePrevious) {
			// Cache previous-frame corners per node per refresh, mirroring the current-frame
			// path below. The dirty-bounds collect projects each node's previous corners
			// REDUNDANTLY — once while walking the dynamic container's whole subtree
			// (transformedSubtreeBoundsRect) and again when the child is visited as its own
			// dirty node — so without this the spinning cube re-projects every face/label's
			// previous corners 2-3x/frame. One cache lookup collapses that to once.
			static ActiveCornerCache prevCache;
			const int pid = nodeIndex(node);
			const uint64_t pserial = treeState().refreshSerial;
			if (prevCache.serial != pserial) {
				resetCache(prevCache.entries, kActiveCornerCacheSlots);
				prevCache.serial = pserial;
			}
			if (pid >= 0) {
				CornerTransformCacheEntry &e = prevCache.entries[pid & (kActiveCornerCacheSlots - 1)];
				if (e.nodeId != pid) {
					if (e.nodeId != -1) {
						// Slot collision with another node this refresh: compute uncached.
						transformRectCorners(node, true, node.layout.previous_x, node.layout.previous_y,
						                     node.layout.previous_width, node.layout.previous_height, xs, ys);
						return;
					}
					transformRectCorners(node, true, node.layout.previous_x, node.layout.previous_y,
					                     node.layout.previous_width, node.layout.previous_height, e.xs, e.ys);
					e.nodeId = pid;
				}
				for (int i = 0; i < 4; i++) { xs[i] = e.xs[i]; ys[i] = e.ys[i]; }
				return;
			}
			transformRectCorners(node, true, node.layout.previous_x, node.layout.previous_y,
			                     node.layout.previous_width, node.layout.previous_height, xs, ys);
			return;
		}
		static ActiveCornerCache cache;
		const int id = nodeIndex(node);
		const uint64_t serial = treeState().refreshSerial;
		if (cache.serial != serial) {
			resetCache(cache.entries, kActiveCornerCacheSlots);
			cache.serial = serial;
		}
		if (id >= 0) {
			CornerTransformCacheEntry &e = cache.entries[id & (kActiveCornerCacheSlots - 1)];
			if (e.nodeId != id) {
				if (e.nodeId != -1) {
					transformRectCorners(node, false, node.layout.x, node.layout.y,
					                     node.layout.width, node.layout.height, xs, ys);
					return;
				}
				transformRectCorners(node, false, node.layout.x, node.layout.y,
				                     node.layout.width, node.layout.height, e.xs, e.ys);
				e.nodeId = id;
			}
			for (int i = 0; i < 4; i++) { xs[i] = e.xs[i]; ys[i] = e.ys[i]; }
			return;
		}
		transformRectCorners(node, false, node.layout.x, node.layout.y,
		                     node.layout.width, node.layout.height, xs, ys);
#else
		transformRectCorners(node, usePrevious,
		    usePrevious ? node.layout.previous_x : node.layout.x,
		    usePrevious ? node.layout.previous_y : node.layout.y,
		    usePrevious ? node.layout.previous_width : node.layout.width,
		    usePrevious ? node.layout.previous_height : node.layout.height, xs, ys);
#endif
	}
};

void appendReliefBordersWithAlpha(const Node &node, uint8_t parentAlpha)
{
	using namespace gea::framework::graphics;
	const int w = node.layout.width, h = node.layout.height;
	if (w <= 0 || h <= 0) return;
	int widths[4];
	for (int side = 0; side < 4; ++side)
		widths[side] = std::min(computedBorderWidth(node.computedStyle(), side), side % 2 ? w / 2 : h / 2);
	const bool transformed = ViewGeometry::hasTransformChain(node, false);
	for (int side = 0; side < 4; ++side) {
		if (widths[side] <= 0) continue;
		const int relief = rstyle(node.computedStyle()).border_relief[side];
		const int bands = relief == 1 || relief == 2 ? 2 : 1;
		const auto color = borderPaintColor(node.computedStyle(), side);
		int r, g, b, a;
		pixel::unpackNative8(color, &r, &g, &b, &a);
		// CSS permits UA-defined relief shades. Mixing with white keeps even a
		// black currentColor border visibly raised or recessed.
		const auto light = pixel::nativeColor((r * 3 + 510) / 5, (g * 3 + 510) / 5, (b * 3 + 510) / 5);
		const auto dark = pixel::nativeColor(r * 3 / 5, g * 3 / 5, b * 3 / 5);
		for (int band = 0; band < bands; ++band) {
			int16_t ringX[2][4], ringY[2][4];
			for (int ring = 0; ring < 2; ++ring) {
				int inset[4];
				for (int edge = 0; edge < 4; ++edge) inset[edge] = widths[edge] * (band + ring) / bands;
				const int left = node.layout.x + inset[3], right = node.layout.x + w - inset[1];
				const int top = node.layout.y + inset[0], bottom = node.layout.y + h - inset[2];
				const int px[4] = {left, right, right, left}, py[4] = {top, top, bottom, bottom};
				for (int corner = 0; corner < 4; ++corner) {
					if (transformed) ViewGeometry::transformPoint(node, false, px[corner], py[corner], 0, &ringX[ring][corner], &ringY[ring][corner]);
					else { ringX[ring][corner] = px[corner]; ringY[ring][corner] = py[corner]; }
				}
			}
			const int next = (side + 1) % 4;
			const int16_t xs[4] = {ringX[0][side], ringX[0][next], ringX[1][next], ringX[1][side]};
			const int16_t ys[4] = {ringY[0][side], ringY[0][next], ringY[1][next], ringY[1][side]};
			const bool inset = relief == 3 || (relief == 1 && band == 0) || (relief == 2 && band == 1);
			const bool shadedDark = (side == 0 || side == 3) == inset;
			int bx0, by0, bx1, by1; boundsFromCorners(xs, ys, &bx0, &by0, &bx1, &by1);
			appendFillQuadWithAlpha(xs, ys, !isShadedBorderRelief(relief) ? color : shadedDark ? dark : light,
			                        borderPaintAlpha(node.computedStyle(), side), parentAlpha, bx0, by0, bx1 - bx0 + 1, by1 - by0 + 1);
		}
	}
}

void appendBorderSideWithAlpha(const Node &node, int side, uint16_t color, uint8_t alpha, uint8_t parentAlpha, bool transformed)
{
	const int x = node.layout.x;
	const int y = node.layout.y;
	const int w = node.layout.width;
	const int h = node.layout.height;
	const int borderWidth = computedBorderWidth(node.computedStyle(), side);
	if (borderWidth <= 0) return;
	int sx = x;
	int sy = y;
	int sw = w;
	int sh = h;
	if (side == 0) {
		sh = std::min(borderWidth, h);
	} else if (side == 1) {
		sw = std::min(borderWidth, w);
		sx = x + w - sw;
	} else if (side == 2) {
		sh = std::min(borderWidth, h);
		sy = y + h - sh;
	} else {
		sw = std::min(borderWidth, w);
	}
	// Horizontal edges own the corners. Avoid compositing a translucent
	// asymmetric border twice where two side rectangles would overlap.
	if (side == 1 || side == 3) {
		const int top = std::min<int>(computedBorderWidth(node.computedStyle(), 0), h);
		const int bottom = std::min<int>(computedBorderWidth(node.computedStyle(), 2), h - top);
		sy += top;
		sh -= top + bottom;
	}
	if (sw <= 0 || sh <= 0) return;
	if (transformed) {
		int16_t xs[4], ys[4];
		ViewGeometry::transformRectCorners(node, false, sx, sy, sw, sh, xs, ys);
		int bx0, by0, bx1, by1;
		boundsFromCorners(xs, ys, &bx0, &by0, &bx1, &by1);
		appendFillQuadWithAlpha(xs,
		                        ys,
		                        color,
		                        alpha,
		                        parentAlpha,
		                        bx0,
		                        by0,
		                        bx1 - bx0 + 1,
		                        by1 - by0 + 1,
		                        sx,
		                        sy,
		                        sw,
		                        sh,
		                        true);
	} else {
		appendFillRectWithAlpha(sx,
		                        sy,
		                        sw,
		                        sh,
		                        color,
		                        alpha,
		                        parentAlpha,
		                        sx,
		                        sy,
		                        sw,
		                        sh);
	}
}

void appendSideBordersWithAlpha(const Node &node, uint8_t parentAlpha)
{
	const int w = node.layout.width;
	const int h = node.layout.height;
	if (hasBorderRelief(node.computedStyle())) { appendReliefBordersWithAlpha(node, parentAlpha); return; }
	const bool textClippedTransform = StyleValues::hasTextBackgroundClip(node.computedStyle()) &&
	    ViewGeometry::hasTransformChain(node, false) && !isFullyRoundedShape(node);
	if (w <= 0 || h <= 0 || (!hasSideBorder(node.computedStyle()) && !borderColorsDiffer(node.computedStyle()) && !textClippedTransform)) return;

	const bool transformed = ViewGeometry::hasTransformChain(node, false);
	for (int side = 0; side < 4; ++side)
		appendBorderSideWithAlpha(node, side, borderPaintColor(node.computedStyle(), side), borderPaintAlpha(node.computedStyle(), side), parentAlpha, transformed);
}

// background-clip: border-area paints the background only where the border
// strokes, whatever the border color. Trace the geometry the border painters
// use: one stroke for a uniform width, side rectangles otherwise.
void recordBorderAreaFill(const Node &node, uint8_t parentAlpha)
{
	const bool transformed = ViewGeometry::hasTransformChain(node, false);
	if (node.computedStyle().border_width > 0 && !hasSideBorder(node.computedStyle()) && !transformed) {
		appendStrokeWithAlpha(node, parentAlpha, node.computedStyle().bg_color, node.computedStyle().bg_alpha);
		return;
	}
	for (int side = 0; side < 4; ++side)
		appendBorderSideWithAlpha(node, side, node.computedStyle().bg_color, node.computedStyle().bg_alpha, parentAlpha, transformed);
}

#if GEA_CSS_BACKGROUND_LAYERS
// The rects background-clip: border-area paints in the box (x, y, w, h): one
// per border side with a width (border-style none and hidden leave none). A
// radius larger than the border curves the inner edge; the rects stop at the
// padding box, so the sliver inside that curve stays unpainted.
// The border area of a box with rounded corners: the ring between its
// rounded border edge and its rounded padding edge, as runs of rows that
// share the same spans (at most two per row). Pixel centres decide coverage.
void borderAreaRingRects(const Node &node, int x, int y, int w, int h, std::vector<std::array<int, 4>> &rects)
{
	const auto &s = node.computedStyle();
	const int bt = computedBorderWidth(s, 0), br = computedBorderWidth(s, 1), bb = computedBorderWidth(s, 2), bl = computedBorderWidth(s, 3);
	int16_t rx8[4], ry8[4];
	resolvedBorderRadii8(node, rx8, ry8);
	double orx[4], ory[4], irx[4], iry[4];
	const int sideX[4] = {bl, br, br, bl}, sideY[4] = {bt, bt, bb, bb};
	for (int i = 0; i < 4; ++i) {
		orx[i] = rx8[i] / 8.0; ory[i] = ry8[i] / 8.0;
		irx[i] = std::max(0.0, orx[i] - sideX[i]); iry[i] = std::max(0.0, ory[i] - sideY[i]);
	}
	// Left and right edges of a rounded rect [x0,x1)x[y0,y1) at row centre cy.
	auto span = [](double x0, double y0, double x1, double y1, const double *rx, const double *ry, double cy, double &left, double &right) {
		left = x0; right = x1;
		auto inset = [](double r, double ryv, double d) { if (r <= 0 || ryv <= 0 || d >= ryv) return 0.0; const double t = (ryv - d) / ryv; return r - r * std::sqrt(std::max(0.0, 1.0 - t * t)); };
		left = std::max(left, x0 + std::max(inset(rx[0], ry[0], cy - y0), inset(rx[3], ry[3], y1 - cy)));
		right = std::min(right, x1 - std::max(inset(rx[1], ry[1], cy - y0), inset(rx[2], ry[2], y1 - cy)));
	};
	int run[4] = {0, 0, 0, 0}, runTop = y;
	auto flush = [&](int bottom) {
		if (bottom <= runTop) return;
		if (run[1] > run[0]) rects.push_back({run[0], runTop, run[1] - run[0], bottom - runTop});
		if (run[3] > run[2]) rects.push_back({run[2], runTop, run[3] - run[2], bottom - runTop});
	};
	for (int row = y; row < y + h; ++row) {
		const double cy = row + 0.5;
		double ol, orr;
		span(x, y, x + w, y + h, orx, ory, cy, ol, orr);
		int seg[4] = {static_cast<int>(std::lround(ol)), static_cast<int>(std::lround(orr)), 0, 0};
		if (cy > y + bt && cy < y + h - bb && w - bl - br > 0) {
			double il, ir;
			span(x + bl, y + bt, x + w - br, y + h - bb, irx, iry, cy, il, ir);
			const int l = static_cast<int>(std::lround(il)), r = static_cast<int>(std::lround(ir));
			if (r > l) { seg[2] = std::max(r, seg[0]); seg[3] = seg[1]; seg[1] = std::min(l, seg[1]); }
		}
		if (row == y || std::memcmp(seg, run, sizeof run) != 0) {
			flush(row);
			std::memcpy(run, seg, sizeof run);
			runTop = row;
		}
	}
	flush(y + h);
}

int borderAreaRects(const Node &node, int x, int y, int w, int h, int (*rects)[4])
{
	const auto &s = node.computedStyle();
	const int top = computedBorderWidth(s, 0), right = computedBorderWidth(s, 1);
	const int bottom = computedBorderWidth(s, 2), left = computedBorderWidth(s, 3);
	const int sides[4][4] = {{x, y, w, top}, {x + w - right, y + top, right, h - top - bottom},
	                         {x, y + h - bottom, w, bottom}, {x, y + top, left, h - top - bottom}};
	int count = 0;
	for (const auto &side : sides)
		if (side[2] > 0 && side[3] > 0) std::copy(side, side + 4, rects[count++]);
	return count;
}

// A linear-gradient layer clipped to the border area: each side records the
// layer's whole painting box with the side as bounds, and the replay clips to
// the bounds, so no replay path depends on a PushClip/PopClip pair.
template <typename Append>
__attribute__((noinline)) void recordBorderAreaGradient(const Node &node, Append append)
{
	int rects[4][4];
	const int count = borderAreaRects(node, node.layout.x, node.layout.y, node.layout.width, node.layout.height, rects);
	for (int i = 0; i < count; ++i) {
		DisplayCommand *cmd = append();
		if (!cmd) return;
		cmd->bx = rects[i][0]; cmd->by = rects[i][1]; cmd->bw = rects[i][2]; cmd->bh = rects[i][3];
		cmd->gradient.boundsClip = 1;
	}
}
#endif

// Records a linear-gradient layer under its background-clip. border-area (4)
// records the sides through `side`; border-area text (5) also records the
// whole layer clipped to the text. A transformed box records the whole layer.
template <typename Whole, typename Side>
void recordLinearGradientLayer(const Node &node, int clip, Whole whole, [[maybe_unused]] Side side)
{
#if GEA_CSS_BACKGROUND_LAYERS
	if ((clip == 4 || clip == 5) && !ViewGeometry::hasTransformChain(node, false)) {
		recordBorderAreaGradient(node, side);
		if (clip == 4) return;
	}
#endif
	TextBackgroundClipScope textClip(node, clip);
	whole();
}

// A transformed linear-gradient face paints a uniform border as its edge frame.
bool gradientEdgeCarriesBorder(const Node &node)
{
	return !StyleValues::hasTextBackgroundClip(node.computedStyle()) && uniformBorderWidth(node.computedStyle()) > 0 && !hasBorderRelief(node.computedStyle()) &&
	       !hasSideBorder(node.computedStyle()) && !borderColorsDiffer(node.computedStyle()) && borderPaintAlpha(node.computedStyle(), 0) > 0 &&
	       !isFullyRoundedShape(node);
}

void recordLinearGradientBackground(const Node &node, uint8_t parentAlpha)
{
	const int x = node.layout.x;
	const int y = node.layout.y;
	const int w = node.layout.width;
	const int h = node.layout.height;
	if (w <= 0 || h <= 0) return;

	if (!ViewGeometry::hasTransformChain(node, false)) {
		appendLinearGradientRectRaw(node, x, y, w, h);
		return;
	}

	// Transformed (3D/perspective) face: emit ONE per-pixel-shaded gradient quad
	// instead of ~72 solid-color strips. The drawer inverse-maps each screen pixel
	// to face-local space and samples the gradient directly — exact (no banding),
	// alpha-correct, and 1 command vs 72 (the strips were ~575 quads/frame on the
	// 6-face spinning cube, dominating both record and replay).
	int16_t xs[4], ys[4], fx[4], fy[4];
	ViewGeometry::transformRectCorners(node, false, x, y, w, h, xs, ys, fx, fy);
	int bx0, by0, bx1, by1;
	boundsFromCorners(xs, ys, &bx0, &by0, &bx1, &by1);
	DisplayCommand *cmd = DisplayList::instance().append();
	if (!cmd) return;
	cmd->type = DisplayCommandType::FillTransformedLinearGradient;
	cmd->bx = bx0;
	cmd->by = by0;
	cmd->bw = bx1 - bx0 + 1;
	cmd->bh = by1 - by0 + 1;
	auto &g = cmd->transformedGradient;
	g.x0 = xs[0]; g.y0 = ys[0];
	g.x1 = xs[1]; g.y1 = ys[1];
	g.x2 = xs[2]; g.y2 = ys[2];
	g.x3 = xs[3]; g.y3 = ys[3];
	g.fx0 = fx[0]; g.fy0 = fy[0];
	g.fx1 = fx[1]; g.fy1 = fy[1];
	g.fx2 = fx[2]; g.fy2 = fy[2];
	g.fx3 = fx[3]; g.fy3 = fy[3];
	g.lx = static_cast<int16_t>(x);
	g.ly = static_cast<int16_t>(y);
	g.lw = static_cast<int16_t>(w);
	g.lh = static_cast<int16_t>(h);
	g.fromColor = rstyle(node.computedStyle()).bg_gradient_from_color;
	g.midColor = rstyle(node.computedStyle()).bg_gradient_mid_color;
	g.toColor = rstyle(node.computedStyle()).bg_gradient_to_color;
	g.midStop = static_cast<uint16_t>(rstyle(node.computedStyle()).bg_gradient_mid_stop);
	g.toStop = static_cast<uint16_t>(gradientToStop(node));
	g.angle = static_cast<int16_t>(rstyle(node.computedStyle()).bg_gradient_angle);
	g.fromAlpha = rstyle(node.computedStyle()).bg_gradient_from_alpha;
	g.midAlpha = rstyle(node.computedStyle()).bg_gradient_mid_alpha;
	g.toAlpha = rstyle(node.computedStyle()).bg_gradient_to_alpha;
	g.hasMid = rstyle(node.computedStyle()).bg_gradient_has_mid ? 1 : 0;
	g.space = rstyle(node.computedStyle()).bg_gradient_space;
	g.backfaceHidden = node.computedStyle().backface_hidden ? 1 : 0;
	// Transformed rectangular borders ride this command as an edge frame (the
	// span rasterizer paints the first/last edgeWidth px of every span, tracing
	// the quad outline). Emitting projected stroke quads instead would disarm
	// the transform-reproject fast path every frame.
	if (gradientEdgeCarriesBorder(node)) {
		g.edgeColor = borderPaintColor(node.computedStyle(), 0);
		g.edgeAlpha = borderPaintAlpha(node.computedStyle(), 0);
		const int ew = uniformBorderWidth(node.computedStyle()) < 1 ? 1 : uniformBorderWidth(node.computedStyle());
		g.edgeWidth = static_cast<uint8_t>(ew > 8 ? 8 : ew);
	} else {
		g.edgeColor = 0;
		g.edgeAlpha = 0;
		g.edgeWidth = 0;
	}
}

void recordRadialGradientBackground(const Node &node)
{
	if (!rstyle(node.computedStyle()).bg_radial_gradient) return;
	const int x = node.layout.x;
	const int y = node.layout.y;
	const int w = node.layout.width;
	const int h = node.layout.height;
	if (w <= 0 || h <= 0) return;
	if (ViewGeometry::hasTransformChain(node, false)) return;
	appendRadialGradientRectRaw(node, x, y, w, h);
}

DisplayCommand *appendOverlayLinearGradientRectRaw(const Node &node, int x, int y, int w, int h)
{
	return appendLinearGradientRectRaw(node,
	                            x,
	                            y,
	                            w,
	                            h,
	                            rstyle(node.computedStyle()).bg_overlay_gradient_from_color,
	                            rstyle(node.computedStyle()).bg_overlay_gradient_mid_color,
	                            rstyle(node.computedStyle()).bg_overlay_gradient_to_color,
	                            rstyle(node.computedStyle()).bg_overlay_gradient_mid_stop,
	                            rstyle(node.computedStyle()).bg_overlay_gradient_to_stop,
	                            rstyle(node.computedStyle()).bg_overlay_gradient_angle,
	                            rstyle(node.computedStyle()).bg_overlay_gradient_from_alpha,
	                            rstyle(node.computedStyle()).bg_overlay_gradient_mid_alpha,
	                            rstyle(node.computedStyle()).bg_overlay_gradient_to_alpha,
	                            rstyle(node.computedStyle()).bg_overlay_gradient_has_mid,
	                            backgroundLayerBlend(node, rstyle(node.computedStyle()).bg_overlay_gradient_layer),
	                            rstyle(node.computedStyle()).bg_overlay_gradient_space);
}

void recordOverlayLinearGradientBackground(const Node &node)
{
	if (!rstyle(node.computedStyle()).bg_overlay_gradient) return;
	const int w = node.layout.width;
	const int h = node.layout.height;
	if (w <= 0 || h <= 0) return;
	if (ViewGeometry::hasTransformChain(node, false)) return;
	appendOverlayLinearGradientRectRaw(node, node.layout.x, node.layout.y, w, h);
}

#if GEA_CSS_BACKGROUND_IMAGES
// A decoded url() layer image.
struct BackgroundImage {
	int id = -1, width = 0, height = 0;
	const gea::framework::graphics::pixel::native_t *pixels = nullptr;
	const uint8_t *alpha = nullptr;
};

// One tile of a url() layer at (x, y), w x h: a blit, scaled unless the tile
// has the image's own size. It clips to its bounds, which the caller sets.
// corners: the painting area's corner radii when the tile covers it whole,
// drawn by the rounded scaled blit; null or zero keeps the plain blits.
DisplayCommand *appendBackgroundImageTile(const BackgroundImage &image, int x, int y, int w, int h, const int16_t *corners, uint8_t blend)
{
	DisplayCommand *cmd = DisplayList::instance().append();
	if (!cmd) return nullptr;
	DisplayList::instance().retainImage(image.id);
	const bool rounded = corners && (corners[0] > 0 || corners[1] > 0 || corners[2] > 0 || corners[3] > 0);
	if (w == image.width && h == image.height && !rounded) {
		cmd->type = DisplayCommandType::BlitImage;
		cmd->blit.pixels = image.pixels;
		cmd->blit.alpha = image.alpha;
		cmd->blit.sourceWidth = static_cast<int16_t>(image.width);
		cmd->blit.sourceHeight = static_cast<int16_t>(image.height);
		cmd->blit.dx = static_cast<int16_t>(x);
		cmd->blit.dy = static_cast<int16_t>(y);
		cmd->blit.sourcePacked = 0;
		cmd->blit.boundsClip = 1;
		cmd->blit.blend = blend;
	} else {
		cmd->type = DisplayCommandType::BlitImageScaled;
		cmd->scaledBlit.pixels = image.pixels;
		cmd->scaledBlit.alpha = image.alpha;
		cmd->scaledBlit.sourceWidth = static_cast<int16_t>(image.width);
		cmd->scaledBlit.sourceHeight = static_cast<int16_t>(image.height);
		cmd->scaledBlit.dx = static_cast<int16_t>(x);
		cmd->scaledBlit.dy = static_cast<int16_t>(y);
		cmd->scaledBlit.dw = static_cast<int16_t>(w);
		cmd->scaledBlit.dh = static_cast<int16_t>(h);
		cmd->scaledBlit.tl = rounded ? corners[0] : 0;
		cmd->scaledBlit.tr = rounded ? corners[1] : 0;
		cmd->scaledBlit.br = rounded ? corners[2] : 0;
		cmd->scaledBlit.bl = rounded ? corners[3] : 0;
		cmd->scaledBlit.boundsClip = 1;
		cmd->scaledBlit.blend = blend;
	}
	return cmd;
}
#endif

// Background positioning and painting areas are distinct. In particular, the
// document canvas paints beyond the root box without stretching its images.
bool recordPlacedBackgrounds(const Node &geometry, const Node &source, bool canvas)
{
	const auto &r = rstyle(source.computedStyle());
	if (!canvas && r.bg_size_list < 0 && r.bg_position_list < 0 && r.bg_repeat_list < 0 &&
	    r.bg_attachment_list < 0 && r.bg_origin_list < 0 && r.bg_image_list < 0) return false;
	if (ViewGeometry::hasTransformChain(geometry, false)) return false;
	const int nodeId = ViewGeometry::nodeIndex(geometry);
#if GEA_CSS_BACKGROUND_IMAGES
	int imageLayers = 0;
	const auto *images = r.bg_image_list >= 0 ? StyleValues::backgroundImageLayers(source.computedStyle(), imageLayers) : nullptr;
#endif
	for (int layer = r.bg_image_layer_count-1; layer >= 0; --layer) {
		const bool linear = source.computedStyle().bg_fill == 1 && layer == r.bg_gradient_layer;
		const bool overlay = r.bg_overlay_gradient && layer == r.bg_overlay_gradient_layer;
		const bool radial = r.bg_radial_gradient && layer == r.bg_radial_gradient_layer;
#if GEA_CSS_BACKGROUND_IMAGES
		BackgroundImage image;
		for (int i = 0; i < imageLayers; ++i)
			if (images[i].layer == layer && images[i].image >= 0) {
				auto &store = gea::framework::graphics::ImageStore::instance();
				image.id = images[i].image;
				image.pixels = store.currentPixels(image.id);
				image.alpha = store.currentAlpha(image.id);
				image.width = store.width(image.id);
				image.height = store.height(image.id);
			}
		const bool raster = image.pixels && image.width > 0 && image.height > 0;
#else
		constexpr bool raster = false;
#endif
		if (!linear && !overlay && !radial && !raster) continue;
		const auto p = StyleValues::backgroundPlacement(source.computedStyle(), nodeId, layer,
		    geometry.layout.x, geometry.layout.y, geometry.layout.width, geometry.layout.height
#if GEA_CSS_BACKGROUND_IMAGES
		    , raster ? image.width : 0, raster ? image.height : 0
#endif
		    );
		if (p.width <= 0 || p.height <= 0) continue;
		int x = canvas ? 0 : geometry.layout.x, y = canvas ? 0 : geometry.layout.y;
		int w = canvas ? treeState().mountedWidth : geometry.layout.width;
		int h = canvas ? treeState().mountedHeight : geometry.layout.height;
		const int clip = canvas ? 0 : StyleValues::backgroundClip(source.computedStyle(), layer);
		if (clip == 1 || clip == 2) {
			int inset[4];
			for (int i = 0; i < 4; ++i) inset[i] = computedBorderWidth(geometry.computedStyle(), i) +
			    (clip == 2 ? std::max<int>(0, geometry.computedStyle().padding[i]) : 0);
			x += inset[3]; y += inset[0]; w -= inset[1]+inset[3]; h -= inset[0]+inset[2];
		}
		if (w <= 0 || h <= 0) continue;
		// Rounded corners clip the painting area (CSS Backgrounds 3, 5.3): the
		// padding and content edges take the outer radii less the edges inside
		// them. An image tile covering the whole area carries them itself, so
		// every replay path cuts its corners; other tiles stay rectangular.
		int16_t corners[4] = {0, 0, 0, 0};
		bool rounded = false;
		if (!canvas && clip <= 2 && raster && hasAnyRadius(geometry)) {
			int16_t rx8[4], ry8[4];
			resolvedBorderRadii8(geometry, rx8, ry8);
			for (int i = 0; i < 4; ++i) {
				const int sideX = i == 0 || i == 3 ? 3 : 1, sideY = i < 2 ? 0 : 2;
				const int insetX = clip == 0 ? 0 : computedBorderWidth(geometry.computedStyle(), sideX) + (clip == 2 ? std::max<int>(0, geometry.computedStyle().padding[sideX]) : 0);
				const int insetY = clip == 0 ? 0 : computedBorderWidth(geometry.computedStyle(), sideY) + (clip == 2 ? std::max<int>(0, geometry.computedStyle().padding[sideY]) : 0);
				corners[i] = static_cast<int16_t>(std::max(0, (std::min(rx8[i] - 8 * insetX, ry8[i] - 8 * insetY) + 4) / 8));
				rounded |= corners[i] > 0;
			}
		}
		// Records the tiles that meet the area (cx, cy, cw, ch) under a clip to it.
		// A border-area side's linear tiles also clip to their bounds, since the
		// dirty-region replays skip clip commands. False when the list is full.
		int blendOverride = -1;
		const auto paintArea = [&](int cx, int cy, int cw, int ch, [[maybe_unused]] bool boundsClip) {
			auto *begin = DisplayList::instance().append();
			if (!begin) return false;
			begin->type = DisplayCommandType::PushClip;
			begin->bx = begin->clip.x = cx; begin->by = begin->clip.y = cy;
			begin->bw = begin->clip.w = cw; begin->bh = begin->clip.h = ch; begin->clip.nodeId = -1;
			begin->clip.shaped = 0;
			struct TileAxis { double start, step; int count; };
			auto axis = [](int position, int size, int mode, int area, int areaSize, int clipStart, int clipSize) -> TileAxis {
				if (mode == 1) return {static_cast<double>(position), static_cast<double>(size), 1};
				if (mode == 3) {
					const int count = areaSize/size;
					if (count < 2) return {static_cast<double>(position), static_cast<double>(size), 1};
					return {static_cast<double>(area), static_cast<double>(areaSize-size)/(count-1), count};
				}
				const int start = position + static_cast<int>(std::floor(static_cast<double>(clipStart-position)/size))*size;
				return {static_cast<double>(start), static_cast<double>(size), (clipStart+clipSize-start+size-1)/size};
			};
			const auto ax = axis(p.x,p.width,p.repeatX,p.areaX,p.areaWidth,cx,cw), ay = axis(p.y,p.height,p.repeatY,p.areaY,p.areaHeight,cy,ch);
			for (int row = 0; row < ay.count; ++row) for (int col = 0; col < ax.count; ++col) {
				const int tx = std::lround(ax.start+col*ax.step), ty = std::lround(ay.start+row*ay.step);
				if (tx >= cx+cw || ty >= cy+ch || tx+p.width <= cx || ty+p.height <= cy) continue;
				DisplayCommand *paint = nullptr;
#if GEA_CSS_BACKGROUND_IMAGES
				if (raster) paint = appendBackgroundImageTile(image, tx, ty, p.width, p.height,
				    rounded && tx == cx && ty == cy && p.width == cw && p.height == ch ? corners : nullptr,
				    blendOverride >= 0 ? static_cast<uint8_t>(blendOverride) : imageLayerBlend(source, layer, clip));
				else
#endif
				if (linear) paint = appendLinearGradientRectRaw(source,tx,ty,p.width,p.height);
				else if (radial) paint = appendRadialGradientRectRaw(source,tx,ty,p.width,p.height);
				else paint = appendLinearGradientRectRaw(source,tx,ty,p.width,p.height,
				    r.bg_overlay_gradient_from_color,r.bg_overlay_gradient_mid_color,r.bg_overlay_gradient_to_color,
				    r.bg_overlay_gradient_mid_stop,r.bg_overlay_gradient_to_stop,r.bg_overlay_gradient_angle,
				    r.bg_overlay_gradient_from_alpha,r.bg_overlay_gradient_mid_alpha,r.bg_overlay_gradient_to_alpha,r.bg_overlay_gradient_has_mid,
				    backgroundLayerBlend(source, layer), r.bg_overlay_gradient_space);
				// Radius belongs to the painting box, never to each repeated image.
				if (paint) {
					auto &cmd = *paint;
					if (!raster && radial) cmd.radialGradient.tl = cmd.radialGradient.tr = cmd.radialGradient.br = cmd.radialGradient.bl = 0;
					else if (!raster) cmd.gradient.tl = cmd.gradient.tr = cmd.gradient.br = cmd.gradient.bl = 0;
					cmd.bx = std::max(cx, tx); cmd.by = std::max(cy, ty);
					cmd.bw = std::min(cx+cw,tx+p.width)-cmd.bx; cmd.bh = std::min(cy+ch,ty+p.height)-cmd.by;
#if GEA_GRADIENT_BOUNDS_CLIP
					if (!radial && !raster) cmd.gradient.boundsClip = boundsClip;
#endif
				}
			}
			auto *end = DisplayList::instance().append();
			if (end) { end->type = DisplayCommandType::PopClip; end->bx = cx; end->by = cy; end->bw = cw; end->bh = ch; end->clip.nodeId = -1; }
			return true;
		};
#if GEA_CSS_BACKGROUND_LAYERS && GEA_CSS_BACKGROUND_IMAGES
		// A border-box image layer whose lower paint is only the border area
		// blends there and paints normally inside it (imageLayerBlend).
		if (raster && clip == 0 && !canvas && !imageLayerBlend(source, layer, clip)) {
			const uint8_t mode = backgroundLayerBlend(source, layer);
			bool borderAreaBelow = false;
			for (int lower = layer + 1; lower < r.bg_image_layer_count; ++lower)
				borderAreaBelow |= StyleValues::backgroundClip(source.computedStyle(), lower) == 4;
			if (mode && borderAreaBelow) {
				const auto &gs = geometry.computedStyle();
				const int bt = computedBorderWidth(gs, 0), br = computedBorderWidth(gs, 1), bb = computedBorderWidth(gs, 2), bl = computedBorderWidth(gs, 3);
				blendOverride = 0;
				if (w - bl - br > 0 && h - bt - bb > 0 && !paintArea(x + bl, y + bt, w - bl - br, h - bt - bb, true)) return true;
				blendOverride = mode;
				std::vector<std::array<int, 4>> ring;
				if (hasAnyRadius(geometry)) borderAreaRingRects(geometry, x, y, w, h, ring);
				else {
					int rects[4][4];
					const int count = borderAreaRects(geometry, x, y, w, h, rects);
					for (int i = 0; i < count; ++i) ring.push_back({rects[i][0], rects[i][1], rects[i][2], rects[i][3]});
				}
				for (const auto &rect : ring)
					if (!paintArea(rect[0], rect[1], rect[2], rect[3], true)) return true;
				blendOverride = -1;
				continue;
			}
		}
#endif
#if GEA_CSS_BACKGROUND_LAYERS && GEA_CSS_BACKGROUND_IMAGES
		// A blended image layer whose lower paint is all clipped to the text
		// blends inside the text and paints normally outside it.
		if (raster && clip != 3 && clip != 5 && !canvas && !imageLayerBlend(source, layer, clip)) {
			const uint8_t mode = backgroundLayerBlend(source, layer);
			bool textBelow = mode != 0;
			for (int lower = layer + 1; lower < r.bg_image_layer_count && textBelow; ++lower)
				textBelow = StyleValues::backgroundClip(source.computedStyle(), lower) == 3;
			if (textBelow && source.computedStyle().has_bg)
				textBelow = StyleValues::backgroundClip(source.computedStyle(), r.bg_image_layer_count - 1) == 3;
			if (textBelow) {
				blendOverride = mode;
				{
					TextBackgroundClipScope inside(source, 3);
					if (!paintArea(x, y, w, h, false)) return true;
				}
				blendOverride = 0;
				{
					TextBackgroundClipScope outside(source, 3, true);
					if (!paintArea(x, y, w, h, false)) return true;
				}
				blendOverride = -1;
				continue;
			}
		}
#endif
#if GEA_CSS_BACKGROUND_LAYERS
		// border-area paints the tiles where the border strokes; border-area
		// text adds them under the text.
		if (clip == 4 || clip == 5) {
			if (hasAnyRadius(geometry)) {
				std::vector<std::array<int, 4>> ring;
				borderAreaRingRects(geometry, x, y, w, h, ring);
				for (const auto &rect : ring)
					if (!paintArea(rect[0], rect[1], rect[2], rect[3], true)) return true;
			} else {
				int rects[4][4];
				const int count = borderAreaRects(geometry, x, y, w, h, rects);
				for (int i = 0; i < count; ++i)
					if (!paintArea(rects[i][0], rects[i][1], rects[i][2], rects[i][3], true)) return true;
			}
			if (clip == 4) continue;
		}
#endif
		TextBackgroundClipScope textClip(source, clip);
		if (!paintArea(x, y, w, h, false)) return true;
	}
	return true;
}

void recordTransformedEllipseFill(const Node &node, uint8_t parentAlpha)
{
	const int x = node.layout.x;
	const int y = node.layout.y;
	const int w = node.layout.width;
	const int h = node.layout.height;
	if (w <= 0 || h <= 0) return;

	int bx0, by0, bx1, by1;
	ViewRenderer::transformedBounds(node, false, &bx0, &by0, &bx1, &by1);
	const uint8_t effectiveAlpha = combineAlpha(parentAlpha, node.computedStyle().bg_alpha);
	if (effectiveAlpha != parentAlpha) appendAlphaCommand(effectiveAlpha, bx0, by0, bx1 - bx0 + 1, by1 - by0 + 1);

	const double cx = static_cast<double>(x) + static_cast<double>(w) * 0.5;
	const double cy = static_cast<double>(y) + static_cast<double>(h) * 0.5;
	const double rx = static_cast<double>(w) * 0.5;
	const double ry = static_cast<double>(h) * 0.5;
	int steps = h < 28 ? h : 28;
	if (steps < 6) steps = 6;
	for (int i = 0; i < steps; i++) {
		const int sy = y + (h * i) / steps;
		const int ey = y + (h * (i + 1)) / steps;
		const int sh = ey - sy;
		if (sh <= 0) continue;
		const double midY = static_cast<double>(sy) + static_cast<double>(sh) * 0.5;
		double t = ry > 0.0 ? (midY - cy) / ry : 0.0;
		if (t < -1.0) t = -1.0;
		if (t > 1.0) t = 1.0;
		const double half = rx * std::sqrt(std::max(0.0, 1.0 - t * t));
		const int sx = static_cast<int>(std::lround(cx - half));
		const int sw = static_cast<int>(std::lround(half * 2.0));
		if (sw <= 0) continue;
		int16_t xs[4], ys[4];
		ViewGeometry::transformRectCorners(node, false, sx, sy, sw, sh, xs, ys);
		int qx0, qy0, qx1, qy1;
		boundsFromCorners(xs, ys, &qx0, &qy0, &qx1, &qy1);
		appendFillQuadRaw(xs, ys, node.computedStyle().bg_color, qx0, qy0, qx1 - qx0 + 1, qy1 - qy0 + 1,
		                  sx, sy, sw, sh, true);
	}

	if (effectiveAlpha != parentAlpha) appendAlphaCommand(parentAlpha, bx0, by0, bx1 - bx0 + 1, by1 - by0 + 1);
}

void recordTransformedRoundedRectFill(const Node &node, uint8_t parentAlpha, int backgroundClip = 0)
{
	int inset[4]{};
	if (backgroundClip > 0)
		for (int i = 0; i < 4; ++i)
			inset[i] = computedBorderWidth(node.computedStyle(), i) +
			    (backgroundClip == 2 ? std::max<int>(0, node.computedStyle().padding[i]) : 0);
	const int x = node.layout.x + inset[3];
	const int y = node.layout.y + inset[0];
	const int w = node.layout.width - inset[3] - inset[1];
	const int h = node.layout.height - inset[0] - inset[2];
	if (w <= 0 || h <= 0) return;

	int16_t xs[4], ys[4];
	ViewGeometry::transformRectCorners(node, false, x, y, w, h, xs, ys);
	int bx0, by0, bx1, by1;
	boundsFromCorners(xs, ys, &bx0, &by0, &bx1, &by1);
	const uint8_t effectiveAlpha = combineAlpha(parentAlpha, node.computedStyle().bg_alpha);
	if (effectiveAlpha != parentAlpha) appendAlphaCommand(effectiveAlpha, bx0, by0, bx1 - bx0 + 1, by1 - by0 + 1);
	int16_t rx8[4]{};
	int16_t ry8[4]{};
	resolvedBorderRadii8(node, rx8, ry8);
	for (int i = 0; i < 4; ++i) {
		rx8[i] = std::max(0, int(rx8[i]) - 8 * inset[i == 0 || i == 3 ? 3 : 1]);
		ry8[i] = std::max(0, int(ry8[i]) - 8 * inset[i < 2 ? 0 : 2]);
	}
	DisplayCommand *cmd = DisplayList::instance().append();
	if (cmd) {
		cmd->type = DisplayCommandType::FillTransformedRoundedRect;
		cmd->bx = bx0;
		cmd->by = by0;
		cmd->bw = bx1 - bx0 + 1;
		cmd->bh = by1 - by0 + 1;
		auto &r = cmd->transformedRoundedRect;
		r.x0 = xs[0]; r.y0 = ys[0];
		r.x1 = xs[1]; r.y1 = ys[1];
		r.x2 = xs[2]; r.y2 = ys[2];
		r.x3 = xs[3]; r.y3 = ys[3];
		r.lx = static_cast<int16_t>(x);
		r.ly = static_cast<int16_t>(y);
		r.lw = static_cast<int16_t>(w);
		r.lh = static_cast<int16_t>(h);
		r.tlRx8 = rx8[0]; r.tlRy8 = ry8[0];
		r.trRx8 = rx8[1]; r.trRy8 = ry8[1];
		r.brRx8 = rx8[2]; r.brRy8 = ry8[2];
		r.blRx8 = rx8[3]; r.blRy8 = ry8[3];
		r.color = node.computedStyle().bg_color;
		r.backfaceHidden = node.computedStyle().backface_hidden ? 1 : 0;
		r.ring[0] = r.ring[1] = r.ring[2] = r.ring[3] = 0;
	}

	if (effectiveAlpha != parentAlpha) appendAlphaCommand(parentAlpha, bx0, by0, bx1 - bx0 + 1, by1 - by0 + 1);
}

// A uniform border on a transformed box: one shaded ring between the border
// box and the padding box, each rounded as CSS rounds it.
void recordTransformedBorderRing(const Node &node, uint8_t parentAlpha)
{
	const int x = node.layout.x;
	const int y = node.layout.y;
	const int w = node.layout.width;
	const int h = node.layout.height;
	if (w <= 0 || h <= 0) return;
	// The ring command carries its local box as int16 and each ring width as
	// a byte. A box or border past that (a huge box under a tiny scale) paints
	// its sides as transformed quads instead, with square corners.
	int ring = 0;
	for (int side = 0; side < 4; ++side)
		ring = std::max<int>({ring, node.computedStyle().border_width, rstyle(node.computedStyle()).border_side_width[side]});
	if (w > 32767 || h > 32767 || ring > 255) {
		for (int side = 0; side < 4; ++side)
			appendBorderSideWithAlpha(node, side, borderPaintColor(node.computedStyle(), side), borderPaintAlpha(node.computedStyle(), side), parentAlpha, true);
		return;
	}

	int16_t xs[4], ys[4];
	ViewGeometry::transformRectCorners(node, false, x, y, w, h, xs, ys);
	int bx0, by0, bx1, by1;
	boundsFromCorners(xs, ys, &bx0, &by0, &bx1, &by1);
	const uint8_t effectiveAlpha = combineAlpha(parentAlpha, borderPaintAlpha(node.computedStyle(), 0));
	if (effectiveAlpha != parentAlpha) appendAlphaCommand(effectiveAlpha, bx0, by0, bx1 - bx0 + 1, by1 - by0 + 1);
	int16_t rx8[4]{};
	int16_t ry8[4]{};
	resolvedBorderRadii8(node, rx8, ry8);
	DisplayCommand *cmd = DisplayList::instance().append();
	if (cmd) {
		cmd->type = DisplayCommandType::FillTransformedRoundedRect;
		cmd->bx = bx0;
		cmd->by = by0;
		cmd->bw = bx1 - bx0 + 1;
		cmd->bh = by1 - by0 + 1;
		auto &r = cmd->transformedRoundedRect;
		r.x0 = xs[0]; r.y0 = ys[0];
		r.x1 = xs[1]; r.y1 = ys[1];
		r.x2 = xs[2]; r.y2 = ys[2];
		r.x3 = xs[3]; r.y3 = ys[3];
		r.lx = static_cast<int16_t>(x);
		r.ly = static_cast<int16_t>(y);
		r.lw = static_cast<int16_t>(w);
		r.lh = static_cast<int16_t>(h);
		r.tlRx8 = rx8[0]; r.tlRy8 = ry8[0];
		r.trRx8 = rx8[1]; r.trRy8 = ry8[1];
		r.brRx8 = rx8[2]; r.brRy8 = ry8[2];
		r.blRx8 = rx8[3]; r.blRy8 = ry8[3];
		r.color = borderPaintColor(node.computedStyle(), 0);
		r.backfaceHidden = node.computedStyle().backface_hidden ? 1 : 0;
		for (int i = 0; i < 4; ++i)
			r.ring[i] = static_cast<uint8_t>(std::clamp<int>(computedBorderWidth(node.computedStyle(), i), 1, 255));
	}

	if (effectiveAlpha != parentAlpha) appendAlphaCommand(parentAlpha, bx0, by0, bx1 - bx0 + 1, by1 - by0 + 1);
}

void recordTransformedEllipseStroke(const Node &node, uint8_t parentAlpha)
{
	const int x = node.layout.x;
	const int y = node.layout.y;
	const int w = node.layout.width;
	const int h = node.layout.height;
	if (w <= 0 || h <= 0 || uniformBorderWidth(node.computedStyle()) <= 0) return;

	int bx0, by0, bx1, by1;
	ViewRenderer::transformedBounds(node, false, &bx0, &by0, &bx1, &by1);
	const uint8_t effectiveAlpha = combineAlpha(parentAlpha, borderPaintAlpha(node.computedStyle(), 0));
	if (effectiveAlpha != parentAlpha) appendAlphaCommand(effectiveAlpha, bx0, by0, bx1 - bx0 + 1, by1 - by0 + 1);

	const float cx = static_cast<float>(x) + static_cast<float>(w) * 0.5f;
	const float cy = static_cast<float>(y) + static_cast<float>(h) * 0.5f;
	const float stroke = static_cast<float>(uniformBorderWidth(node.computedStyle()) < 1 ? 1 : uniformBorderWidth(node.computedStyle()));
	const float screenStroke = std::max(1.6f, stroke * 1.2f);
	const float rx = std::max(0.0f, static_cast<float>(w) * 0.5f - stroke * 0.5f);
	const float ry = std::max(0.0f, static_cast<float>(h) * 0.5f - stroke * 0.5f);
	// Segment count adaptive to ring size (~1 segment per 4px of diameter), clamped.
	// Was a flat 256; each segment is a transformed stroke band (record + replay),
	// so this is kept as low as stays visually smooth for the cube's thin rings.
	int segments = (w > h ? w : h) / 4;
	if (segments < 14) segments = 14;
	if (segments > 40) segments = 40;
	const float angStep = (2.0f * kPiF) / static_cast<float>(segments);
	const ViewGeometry::ChainProjector projector = ViewGeometry::prepareProjector(node);
	int16_t prevX = 0;
	int16_t prevY = 0;
	float prevLocalX = 0.0f;
	float prevLocalY = 0.0f;
	for (int i = 0; i <= segments; i++) {
		const float a = static_cast<float>(i) * angStep;
		const float localX = cx + rx * std::cos(a);
		const float localY = cy + ry * std::sin(a);
		int16_t px, py;
		ViewGeometry::projectPoint(projector, localX, localY, 0.0f, &px, &py);
		if (i > 0)
			appendStrokeSegmentBandRaw(prevX, prevY, px, py, screenStroke, borderPaintColor(node.computedStyle(), 0),
			                           prevLocalX, prevLocalY, localX, localY, true);
		prevX = px;
		prevY = py;
		prevLocalX = localX;
		prevLocalY = localY;
	}

	if (effectiveAlpha != parentAlpha) appendAlphaCommand(parentAlpha, bx0, by0, bx1 - bx0 + 1, by1 - by0 + 1);
}

void appendBackgroundGridRectRaw(const Node &node, int x, int y, int w, int h)
{
	if (w <= 0 || h <= 0) return;
	if (ViewGeometry::hasTransformChain(node, false)) {
		int16_t xs[4], ys[4];
		ViewGeometry::transformRectCorners(node, false, x, y, w, h, xs, ys);
		// Corners are TL,TR,BR,BL. Near the horizon (or a far perspective edge) a grid
		// strip projects to under 1px and its two long edges round to the same row/col —
		// a degenerate, zero-area quad the rasterizer can't fill, so the line vanishes.
		// Round the thin axis up to a minimum of 1px so every line still draws.
		if (ys[2] - ys[1] < 1) ys[2] = ys[1] + 1; // right edge height (BR below TR)
		if (ys[3] - ys[0] < 1) ys[3] = ys[0] + 1; // left edge height (BL below TL)
		if (xs[1] - xs[0] < 1) xs[1] = xs[0] + 1; // top edge width (TR right of TL)
		if (xs[2] - xs[3] < 1) xs[2] = xs[3] + 1; // bottom edge width (BR right of BL)
		int bx0, by0, bx1, by1;
		boundsFromCorners(xs, ys, &bx0, &by0, &bx1, &by1);
		appendFillQuadRaw(xs, ys, rstyle(node.computedStyle()).bg_grid_color, bx0, by0, bx1 - bx0 + 1, by1 - by0 + 1,
		                  x, y, w, h, 3);
	} else {
		if (!hasAnyRadius(node)) {
			appendFillRectRaw(x, y, w, h, rstyle(node.computedStyle()).bg_grid_color, x, y, w, h);
			return;
		}
		int runX0 = 0;
		int runX1 = -1;
		int runY = 0;
		int runH = 0;
		auto flushRun = [&]() {
			if (runH > 0 && runX0 <= runX1)
				appendFillRectRaw(runX0, runY, runX1 - runX0 + 1, runH, rstyle(node.computedStyle()).bg_grid_color, runX0, runY, runX1 - runX0 + 1, runH);
			runH = 0;
		};
		for (int py = y; py < y + h; ++py) {
			int rowX0 = x;
			int rowX1 = x + w - 1;
			roundedNodeRowSpan(node, py, &rowX0, &rowX1);
			if (rowX0 > rowX1) {
				flushRun();
				continue;
			}
			if (runH > 0 && rowX0 == runX0 && rowX1 == runX1) {
				++runH;
				continue;
			}
			flushRun();
			runX0 = rowX0;
			runX1 = rowX1;
			runY = py;
			runH = 1;
		}
		flushRun();
	}
}

void recordBackgroundGrid(const Node &node, uint8_t parentAlpha)
{
	if (rstyle(node.computedStyle()).bg_grid_axes == 0) return;
	const auto placement = StyleValues::backgroundPlacement(node.computedStyle(), ViewGeometry::nodeIndex(node), 0, node.layout.x, node.layout.y, node.layout.width, node.layout.height);
	const int x0 = node.layout.x;
	const int y0 = node.layout.y;
	const int x1 = node.layout.x + node.layout.width;
	const int y1 = node.layout.y + node.layout.height;
	if (x1 <= x0 || y1 <= y0) return;

	int bx0 = x0, by0 = y0, bx1 = x1 - 1, by1 = y1 - 1;
	if (ViewGeometry::hasTransformChain(node, false))
		ViewRenderer::transformedBounds(node, false, &bx0, &by0, &bx1, &by1);
	const uint8_t effectiveAlpha = combineAlpha(parentAlpha, rstyle(node.computedStyle()).bg_grid_alpha);
	if (effectiveAlpha != parentAlpha) appendAlphaCommand(effectiveAlpha, bx0, by0, bx1 - bx0 + 1, by1 - by0 + 1);

	if ((rstyle(node.computedStyle()).bg_grid_axes & 1) != 0 && rstyle(node.computedStyle()).bg_grid_line_x > 0) {
		const int step = rstyle(node.computedStyle()).bg_size_list >= 0 ? placement.width : rstyle(node.computedStyle()).bg_grid_step_x > 0 ? rstyle(node.computedStyle()).bg_grid_step_x : rstyle(node.computedStyle()).bg_grid_line_x;
		if (step > 0) {
			for (int x = x0; x < x1; x += step) {
				const int w = std::min<int>(rstyle(node.computedStyle()).bg_grid_line_x, x1 - x);
				appendBackgroundGridRectRaw(node, x, y0, w, y1 - y0);
			}
		}
	}
	if ((rstyle(node.computedStyle()).bg_grid_axes & 2) != 0 && rstyle(node.computedStyle()).bg_grid_line_y > 0) {
		const int step = rstyle(node.computedStyle()).bg_size_list >= 0 ? placement.height : rstyle(node.computedStyle()).bg_grid_step_y > 0 ? rstyle(node.computedStyle()).bg_grid_step_y : rstyle(node.computedStyle()).bg_grid_line_y;
		if (step > 0) {
			for (int y = y0; y < y1; y += step) {
				const int h = std::min<int>(rstyle(node.computedStyle()).bg_grid_line_y, y1 - y);
				appendBackgroundGridRectRaw(node, x0, y, x1 - x0, h);
			}
		}
	}

	if (effectiveAlpha != parentAlpha) appendAlphaCommand(parentAlpha, bx0, by0, bx1 - bx0 + 1, by1 - by0 + 1);
}

#if GEA_CSS_BOX_SHADOW
uint8_t insetShadowAlphaAt(int depth, int solidDepth, int blurRadius, uint8_t baseAlpha)
{
	if (baseAlpha == 0) return 0;
	if (depth < solidDepth) return baseAlpha;
	if (blurRadius <= 0) return 0;
	const int blurDepth = depth - solidDepth;
	if (blurDepth >= blurRadius) return 0;
	double t = 1.0 - (static_cast<double>(blurDepth) + 0.5) / static_cast<double>(blurRadius);
	if (t < 0.0) t = 0.0;
	if (t > 1.0) t = 1.0;
	const int alpha = static_cast<int>(static_cast<double>(baseAlpha) * t * t + 0.5);
	return static_cast<uint8_t>(alpha < 0 ? 0 : alpha > 255 ? 255 : alpha);
}

void appendInsetShadowBand(const Node &node, uint8_t parentAlpha, int x, int y, int w, int h, uint8_t alpha)
{
	if (alpha == 0 || w <= 0 || h <= 0) return;
	if (ViewGeometry::hasTransformChain(node, false)) {
		int16_t xs[4], ys[4];
		ViewGeometry::transformRectCorners(node, false, x, y, w, h, xs, ys);
		int bx0, by0, bx1, by1;
		boundsFromCorners(xs, ys, &bx0, &by0, &bx1, &by1);
		appendFillQuadWithAlpha(xs,
		                        ys,
		                        (GEA_CSS_BOX_SHADOW ? rstyle(node.computedStyle()).box_shadow_color : 0),
		                        alpha,
		                        parentAlpha,
		                        bx0,
		                        by0,
		                        bx1 - bx0 + 1,
		                        by1 - by0 + 1,
		                        x,
		                        y,
		                        w,
		                        h,
		                        true);
		return;
	}
	if (!hasAnyRadius(node)) {
		appendFillRectWithAlpha(x, y, w, h, (GEA_CSS_BOX_SHADOW ? rstyle(node.computedStyle()).box_shadow_color : 0), alpha, parentAlpha, x, y, w, h);
		return;
	}
	int runX0 = 0;
	int runX1 = -1;
	int runY = 0;
	int runH = 0;
	auto flushRun = [&]() {
		if (runH > 0 && runX0 <= runX1)
			appendFillRectWithAlpha(runX0,
			                        runY,
			                        runX1 - runX0 + 1,
			                        runH,
			                        (GEA_CSS_BOX_SHADOW ? rstyle(node.computedStyle()).box_shadow_color : 0),
			                        alpha,
			                        parentAlpha,
			                        runX0,
			                        runY,
			                        runX1 - runX0 + 1,
			                        runH);
		runH = 0;
	};
	for (int py = y; py < y + h; ++py) {
		int rowX0 = x;
		int rowX1 = x + w - 1;
		roundedNodeRowSpan(node, py, &rowX0, &rowX1);
		if (rowX0 > rowX1) {
			flushRun();
			continue;
		}
		if (runH > 0 && rowX0 == runX0 && rowX1 == runX1) {
			++runH;
			continue;
		}
		flushRun();
		runX0 = rowX0;
		runX1 = rowX1;
		runY = py;
		runH = 1;
	}
	flushRun();
}

// The inset shadow is the padding contour minus an offset, spread-adjusted
// hole. Represent both contours explicitly: independent edge bands overlap at
// corners and cannot describe rounded holes or negative spread.
struct ShadowContour {
	float x, y, w, h;
	float rx[4]{}, ry[4]{};
};

void constrainShadowRadii(ShadowContour &shape)
{
	float scale = 1.0f;
	auto constrain = [&](float limit, float sum) {
		if (sum > limit && sum > 0) scale = std::min(scale, std::max(0.0f, limit) / sum);
	};
	constrain(shape.w, shape.rx[0] + shape.rx[1]);
	constrain(shape.w, shape.rx[3] + shape.rx[2]);
	constrain(shape.h, shape.ry[0] + shape.ry[3]);
	constrain(shape.h, shape.ry[1] + shape.ry[2]);
	for (int i = 0; i < 4; ++i) { shape.rx[i] *= scale; shape.ry[i] *= scale; }
}

ShadowContour insetShadowClip(const Node &node)
{
	int border[4];
	for (int i = 0; i < 4; ++i) border[i] = computedBorderWidth(node.computedStyle(), i);
	ShadowContour shape{float(node.layout.x + border[3]), float(node.layout.y + border[0]),
	                    float(std::max(0, node.layout.width - border[3] - border[1])),
	                    float(std::max(0, node.layout.height - border[0] - border[2]))};
	int16_t rx8[4], ry8[4];
	resolvedBorderRadii8(node, rx8, ry8);
	for (int i = 0; i < 4; ++i) {
		shape.rx[i] = std::max(0.0f, rx8[i] * 0.125f - border[(i == 0 || i == 3) ? 3 : 1]);
		shape.ry[i] = std::max(0.0f, ry8[i] * 0.125f - border[i < 2 ? 0 : 2]);
	}
	constrainShadowRadii(shape);
	return shape;
}

ShadowContour insetShadowHole(const ShadowContour &clip, int spread, int ox, int oy)
{
	ShadowContour hole = clip;
	hole.x += spread + ox;
	hole.y += spread + oy;
	hole.w = std::max(0.0f, hole.w - 2 * spread);
	hole.h = std::max(0.0f, hole.h - 2 * spread);
	auto radius = [spread](float r) {
		float adjustment = float(spread);
		if (spread < 0 && r < -spread) {
			const float ratio = r / -spread - 1.0f;
			adjustment *= 1.0f + ratio * ratio * ratio;
		}
		return std::max(0.0f, r - adjustment);
	};
	for (int i = 0; i < 4; ++i) { hole.rx[i] = radius(hole.rx[i]); hole.ry[i] = radius(hole.ry[i]); }
	constrainShadowRadii(hole);
	return hole;
}

bool shadowContourRow(const ShadowContour &shape, int y, int &left, int &right)
{
	const float py = y + 0.5f;
	if (shape.w <= 0 || shape.h <= 0 || py < shape.y || py >= shape.y + shape.h) return false;
	float x0 = shape.x, x1 = shape.x + shape.w;
	for (int i = 0; i < 4; ++i) {
		const bool top = i < 2, isLeft = i == 0 || i == 3;
		const float rx = shape.rx[i], ry = shape.ry[i];
		if (rx <= 0 || ry <= 0) continue;
		const float cy = top ? shape.y + ry : shape.y + shape.h - ry;
		if (top ? py >= cy : py <= cy) continue;
		const float dy = (py - cy) / ry;
		const float inset = rx * (1.0f - std::sqrt(std::max(0.0f, 1.0f - dy * dy)));
		if (isLeft) x0 = std::max(x0, shape.x + inset);
		else x1 = std::min(x1, shape.x + shape.w - inset);
	}
	left = static_cast<int>(std::ceil(x0 - 0.5f));
	right = static_cast<int>(std::ceil(x1 - 0.5f)) - 1;
	return left <= right;
}

void appendShadowRect(const Node &node, uint8_t parentAlpha, uint8_t alpha, int x, int y, int w, int h)
{
	if (w <= 0 || h <= 0) return;
	const auto color = (GEA_CSS_BOX_SHADOW ? rstyle(node.computedStyle()).box_shadow_color : 0);
	if (!ViewGeometry::hasTransformChain(node, false)) {
		appendFillRectWithAlpha(x, y, w, h, color, alpha, parentAlpha, x, y, w, h);
		return;
	}
	int16_t xs[4], ys[4];
	ViewGeometry::transformRectCorners(node, false, x, y, w, h, xs, ys);
	int x0, y0, x1, y1;
	boundsFromCorners(xs, ys, &x0, &y0, &x1, &y1);
	appendFillQuadWithAlpha(xs, ys, color, alpha, parentAlpha, x0, y0, x1 - x0 + 1, y1 - y0 + 1, x, y, w, h, true);
}

void recordSharpInsetShadow(const Node &node, uint8_t parentAlpha, const ShadowContour &clip, int spread, int ox, int oy)
{
	if (clip.w <= 0 || clip.h <= 0) return;
	const ShadowContour hole = insetShadowHole(clip, spread, ox, oy);
	// A centered, opaque circular ring can use the same native stroke primitive
	// as a border. All other contours use disjoint spans, composited exactly once.
	bool circular = true;
	for (int i = 0; i < 4; ++i) circular &= clip.rx[i] == clip.ry[i] && clip.rx[i] == std::floor(clip.rx[i]) && clip.rx[i] <= std::min(clip.w, clip.h) * 0.5f;
	if (ox == 0 && oy == 0 && spread > 0 && hole.w > 0 && hole.h > 0 && circular &&
	    combineAlpha(parentAlpha, (GEA_CSS_BOX_SHADOW ? rstyle(node.computedStyle()).box_shadow_alpha : 0)) == 255 &&
	    !ViewGeometry::hasTransformChain(node, false)) {
		DisplayCommand *cmd = DisplayList::instance().append();
		if (cmd) {
			cmd->type = DisplayCommandType::StrokeRoundedRect;
			cmd->strokeRoundedRect = {};
			cmd->bx = cmd->strokeRoundedRect.x = static_cast<int16_t>(clip.x);
			cmd->by = cmd->strokeRoundedRect.y = static_cast<int16_t>(clip.y);
			cmd->bw = cmd->strokeRoundedRect.w = static_cast<int16_t>(clip.w);
			cmd->bh = cmd->strokeRoundedRect.h = static_cast<int16_t>(clip.h);
			cmd->strokeRoundedRect.tl = static_cast<int16_t>(clip.rx[0]);
			cmd->strokeRoundedRect.tr = static_cast<int16_t>(clip.rx[1]);
			cmd->strokeRoundedRect.br = static_cast<int16_t>(clip.rx[2]);
			cmd->strokeRoundedRect.bl = static_cast<int16_t>(clip.rx[3]);
			cmd->strokeRoundedRect.lineWidth = spread;
			cmd->strokeRoundedRect.color = (GEA_CSS_BOX_SHADOW ? rstyle(node.computedStyle()).box_shadow_color : 0);
		}
		return;
	}
	struct Run { int left = 0, right = -1, y = 0, height = 0; } runs[2];
	auto flush = [&](Run &run) {
		if (run.height > 0) appendShadowRect(node, parentAlpha, rstyle(node.computedStyle()).box_shadow_alpha, run.left, run.y, run.right - run.left + 1, run.height);
		run.height = 0;
	};
	for (int y = static_cast<int>(clip.y); y < clip.y + clip.h; ++y) {
		int left = 0, right = -1, holeLeft = 0, holeRight = -1;
		const bool hasClip = shadowContourRow(clip, y, left, right);
		const bool hasHole = shadowContourRow(hole, y, holeLeft, holeRight);
		int starts[2] = {left, 0}, ends[2] = {right, -1};
		if (!hasClip) ends[0] = starts[0] - 1;
		else if (hasHole && holeLeft <= right && holeRight >= left) {
			ends[0] = std::min(right, holeLeft - 1);
			starts[1] = std::max(left, holeRight + 1);
			ends[1] = right;
		}
		for (int i = 0; i < 2; ++i) {
			auto &run = runs[i];
			if (starts[i] > ends[i]) { flush(run); continue; }
			if (run.height && run.left == starts[i] && run.right == ends[i]) { ++run.height; continue; }
			flush(run);
			run = Run{starts[i], ends[i], y, 1};
		}
	}
	for (auto &run : runs) flush(run);
}

// Outer shadows start from the border box, not the padding box.
ShadowContour borderBoxShadowContour(const Node &node)
{
	ShadowContour box{float(node.layout.x), float(node.layout.y), float(node.layout.width), float(node.layout.height)};
	int16_t rx8[4], ry8[4];
	resolvedBorderRadii8(node, rx8, ry8);
	for (int i = 0; i < 4; ++i) {
		box.rx[i] = rx8[i] * 0.125f;
		box.ry[i] = ry8[i] * 0.125f;
	}
	constrainShadowRadii(box);
	return box;
}

// CSS Backgrounds' outset-adjusted radius: a small radius grows by less than
// the spread, so a near-square corner stays near square, unless the radius
// already covers the whole side (a pill or a circle keeps its shape).
float outsetShadowRadius(float radius, float outset, float coverage)
{
	if (outset <= 0) return std::max(0.0f, radius + outset);
	if (radius > outset || coverage > 1) return radius + outset;
	const float remainder = 1 - radius / outset;
	return radius + outset * (1 - remainder * remainder * remainder * (1 - coverage * coverage * coverage));
}

ShadowContour outerShadowShape(const ShadowContour &box, int spread, int ox, int oy)
{
	ShadowContour shape = box;
	shape.x += ox - spread;
	shape.y += oy - spread;
	shape.w = std::max(0.0f, box.w + 2 * spread);
	shape.h = std::max(0.0f, box.h + 2 * spread);
	for (int i = 0; i < 4; ++i) {
		const float coverage = box.w > 0 && box.h > 0 ? 2 * std::min(box.rx[i] / box.w, box.ry[i] / box.h) : 0;
		shape.rx[i] = outsetShadowRadius(box.rx[i], spread, coverage);
		shape.ry[i] = outsetShadowRadius(box.ry[i], spread, coverage);
	}
	constrainShadowRadii(shape);
	return shape;
}

// The contour `d` px outside (negative: inside) a rounded shape.
ShadowContour offsetShadowContour(const ShadowContour &shape, float d)
{
	ShadowContour out = shape;
	out.x -= d;
	out.y -= d;
	out.w = std::max(0.0f, shape.w + 2 * d);
	out.h = std::max(0.0f, shape.h + 2 * d);
	for (int i = 0; i < 4; ++i) {
		out.rx[i] = std::max(0.0f, shape.rx[i] + d);
		out.ry[i] = std::max(0.0f, shape.ry[i] + d);
	}
	constrainShadowRadii(out);
	return out;
}

// Gaussian coverage `d` px outside a straight shadow edge. CSS makes the blur
// radius twice the standard deviation.
uint8_t outerShadowAlphaAt(float d, int blur, uint8_t baseAlpha)
{
	return static_cast<uint8_t>(std::lround(baseAlpha * 0.5f * std::erfc(d * 1.41421356f / blur)));
}

// Paints `outer` minus `hole` minus the border-box knockout, merging rows with
// equal spans into rectangles so every pixel composites once.
void appendShadowSpans(const Node &node, uint8_t parentAlpha, uint8_t alpha, const ShadowContour &outer,
                       const ShadowContour *hole, const ShadowContour &box)
{
	if (alpha == 0 || outer.w <= 0 || outer.h <= 0) return;
	const int top = static_cast<int>(std::floor(outer.y));
	const int bottom = static_cast<int>(std::ceil(outer.y + outer.h));
	const int bx = static_cast<int>(std::floor(outer.x));
	const int bw = static_cast<int>(std::ceil(outer.x + outer.w)) - bx;
	// One alpha scope for the whole contour; transformed quads carry their own.
	const bool transformed = ViewGeometry::hasTransformChain(node, false);
	const uint8_t effectiveAlpha = combineAlpha(parentAlpha, alpha);
	const bool scoped = !transformed && effectiveAlpha != parentAlpha;
	if (scoped) appendAlphaCommand(effectiveAlpha, bx, top, bw, bottom - top);
	struct Run { int left = 0, right = -1, y = 0, height = 0; } runs[4];
	auto flush = [&](Run &run) {
		if (run.height <= 0) return;
		const int w = run.right - run.left + 1;
		if (transformed) appendShadowRect(node, parentAlpha, alpha, run.left, run.y, w, run.height);
		else appendFillRectRaw(run.left, run.y, w, run.height, rstyle(node.computedStyle()).box_shadow_color, run.left, run.y, w, run.height);
		run.height = 0;
	};
	auto cut = [](int (*spans)[2], int &count, int left, int right) {
		int kept[4][2], n = 0;
		for (int i = 0; i < count; ++i) {
			const int s0 = spans[i][0], s1 = spans[i][1];
			if (right < s0 || left > s1) {
				kept[n][0] = s0; kept[n][1] = s1; ++n;
				continue;
			}
			if (s0 < left && n < 4) { kept[n][0] = s0; kept[n][1] = left - 1; ++n; }
			if (s1 > right && n < 4) { kept[n][0] = right + 1; kept[n][1] = s1; ++n; }
		}
		for (int i = 0; i < n; ++i) { spans[i][0] = kept[i][0]; spans[i][1] = kept[i][1]; }
		count = n;
	};
	for (int y = top; y < bottom; ++y) {
		int spans[4][2], count = 0, left = 0, right = -1;
		if (shadowContourRow(outer, y, left, right)) { spans[0][0] = left; spans[0][1] = right; count = 1; }
		if (count && hole && shadowContourRow(*hole, y, left, right)) cut(spans, count, left, right);
		if (count && shadowContourRow(box, y, left, right)) cut(spans, count, left, right);
		for (int i = 0; i < 4; ++i) {
			auto &run = runs[i];
			if (i >= count) { flush(run); continue; }
			if (run.height && run.left == spans[i][0] && run.right == spans[i][1]) { ++run.height; continue; }
			flush(run);
			run = Run{spans[i][0], spans[i][1], y, 1};
		}
	}
	for (auto &run : runs) flush(run);
	if (scoped) appendAlphaCommand(parentAlpha, bx, top, bw, bottom - top);
}

// One native rounded fill (lineWidth 0) or ring for a shadow contour.
void appendShadowRoundedRect(const Node &node, uint8_t parentAlpha, uint8_t alpha, const ShadowContour &shape, int lineWidth)
{
	const int x = static_cast<int>(shape.x), y = static_cast<int>(shape.y);
	const int w = static_cast<int>(shape.w), h = static_cast<int>(shape.h);
	if (alpha == 0 || w <= 0 || h <= 0) return;
	int16_t radii[4];
	for (int i = 0; i < 4; ++i) radii[i] = static_cast<int16_t>(std::lround(shape.rx[i]));
	const uint8_t effectiveAlpha = combineAlpha(parentAlpha, alpha);
	if (effectiveAlpha != parentAlpha) appendAlphaCommand(effectiveAlpha, x, y, w, h);
	DisplayCommand *cmd = DisplayList::instance().append();
	if (cmd) {
		cmd->bx = x; cmd->by = y; cmd->bw = w; cmd->bh = h;
		if (lineWidth > 0) {
			cmd->type = DisplayCommandType::StrokeRoundedRect;
			cmd->strokeRoundedRect = {};
			auto &ring = cmd->strokeRoundedRect;
			ring.x = x; ring.y = y; ring.w = w; ring.h = h;
			ring.tl = radii[0]; ring.tr = radii[1]; ring.br = radii[2]; ring.bl = radii[3];
			for (int i = 0; i < 4; ++i) ring.rx8[i] = ring.ry8[i] = static_cast<int16_t>(radii[i] * 8);
			ring.lineWidth = lineWidth;
			ring.color = rstyle(node.computedStyle()).box_shadow_color;
		} else {
			cmd->type = DisplayCommandType::FillRoundedRect;
			auto &fill = cmd->fillRoundedRect;
			fill.x = x; fill.y = y; fill.w = w; fill.h = h;
			fill.tl = radii[0]; fill.tr = radii[1]; fill.br = radii[2]; fill.bl = radii[3];
			fill.color = rstyle(node.computedStyle()).box_shadow_color;
		}
	}
	if (effectiveAlpha != parentAlpha) appendAlphaCommand(parentAlpha, x, y, w, h);
}

// True when `inner`'s bounding rectangle lies inside the convex `outer`: its
// four corners do, so an opaque box over `outer` hides all of `inner`.
bool shadowContourInside(const ShadowContour &inner, const ShadowContour &outer)
{
	if (inner.w <= 0 || inner.h <= 0) return true;
	for (int i = 0; i < 4; ++i) {
		const bool right = i == 1 || i == 2, bottom = i >= 2;
		const float px = right ? inner.x + inner.w : inner.x;
		const float py = bottom ? inner.y + inner.h : inner.y;
		if (px < outer.x || px > outer.x + outer.w || py < outer.y || py > outer.y + outer.h) return false;
		const float rx = outer.rx[i], ry = outer.ry[i];
		if (rx <= 0 || ry <= 0) continue;
		const float dx = (right ? px - (outer.x + outer.w - rx) : outer.x + rx - px) / rx;
		const float dy = (bottom ? py - (outer.y + outer.h - ry) : outer.y + ry - py) / ry;
		if (dx > 0 && dy > 0 && dx * dx + dy * dy > 1) return false;
	}
	return true;
}

// An opaque border-box background paints over whatever the shadow puts under
// the box, so the knockout can be skipped in favour of native rounded fills.
bool outerShadowKnockoutHidden(const Node &node, uint8_t parentAlpha)
{
	if (!node.computedStyle().has_bg || combineAlpha(parentAlpha, node.computedStyle().bg_alpha) != 255) return false;
	if (StyleValues::backgroundClip(node.computedStyle(), rstyle(node.computedStyle()).bg_image_layer_count - 1) != 0) return false;
	if (ViewGeometry::hasTransformChain(node, false) || isDocumentCanvasRoot(node)) return false;
	const int canvasSource = ViewRenderer::canvasBackgroundSource();
	return canvasSource < 0 || &treeState().nodes[canvasSource] != &node;
}

// A sharp shadow of a square box over an opaque background: at most four
// rectangles, the parts of the shadow outside the box. The native rounded fill
// would paint the whole shadow rectangle and let the background cover it, which
// refills the card's own area on every replay.
void appendSharpShadowStrips(const Node &node, uint8_t parentAlpha, uint8_t alpha, const ShadowContour &shape, const ShadowContour &box)
{
	const int sx = static_cast<int>(shape.x), sy = static_cast<int>(shape.y);
	const int sw = static_cast<int>(shape.w), sh = static_cast<int>(shape.h);
	if (alpha == 0 || sw <= 0 || sh <= 0) return;
	const int bx = static_cast<int>(box.x), by = static_cast<int>(box.y);
	const int sx1 = sx + sw, sy1 = sy + sh;
	const int bx1 = bx + static_cast<int>(box.w), by1 = by + static_cast<int>(box.h);
	const uint8_t effectiveAlpha = combineAlpha(parentAlpha, alpha);
	const bool scoped = effectiveAlpha != parentAlpha;
	if (scoped) appendAlphaCommand(effectiveAlpha, sx, sy, sw, sh);
	const auto color = rstyle(node.computedStyle()).box_shadow_color;
	auto strip = [&](int x0, int y0, int x1, int y1) {
		if (x1 > x0 && y1 > y0) appendFillRectRaw(x0, y0, x1 - x0, y1 - y0, color, x0, y0, x1 - x0, y1 - y0);
	};
	if (bx1 <= sx || bx >= sx1 || by1 <= sy || by >= sy1) {
		strip(sx, sy, sx1, sy1);
	} else {
		strip(sx, sy, sx1, std::min(sy1, by));
		strip(sx, std::max(sy, by1), sx1, sy1);
		const int midY0 = std::max(sy, by), midY1 = std::min(sy1, by1);
		strip(sx, midY0, std::min(sx1, bx), midY1);
		strip(std::max(sx, bx1), midY0, sx1, midY1);
	}
	if (scoped) appendAlphaCommand(parentAlpha, sx, sy, sw, sh);
}

// Outer box-shadow: the spread shape, offset, blurred and painted only outside
// the border box. Blur is a Gaussian approximated by constant-alpha bands
// across [-blur, blur] around the shape edge. The caller checks
// box_shadow_alpha first; a box without a shadow pays one byte load.
void recordOuterBoxShadow(const Node &node, uint8_t parentAlpha)
{
	const auto &r = rstyle(node.computedStyle());
	if (r.box_shadow_inset || r.box_shadow_alpha == 0) return;
	if (node.layout.width <= 0 || node.layout.height <= 0) return;
	const ShadowContour box = borderBoxShadowContour(node);
	const ShadowContour shape = outerShadowShape(box, r.box_shadow_spread, r.box_shadow_offset_x, r.box_shadow_offset_y);
	bool native = outerShadowKnockoutHidden(node, parentAlpha);
	for (int i = 0; i < 4; ++i) native &= std::fabs(shape.rx[i] - shape.ry[i]) < 0.5f;
	const int blur = std::max<int>(0, r.box_shadow_blur_radius);
	// Native rounded rects carry int16 geometry. A shadow that reaches past that
	// range (boxes are 32-bit) takes the span path, which saturates its rects.
	native &= shape.x - blur >= -32768.0f && shape.y - blur >= -32768.0f &&
	          shape.x + shape.w + blur <= 32767.0f && shape.y + shape.h + blur <= 32767.0f;
	// Natively painted parts the opaque box fully covers are skipped: a full-
	// screen card would otherwise refill its whole core on every dirty rect.
	if (blur == 0) {
		bool sharp = native;
		for (int i = 0; i < 4; ++i)
			sharp &= shape.rx[i] < 0.5f && shape.ry[i] < 0.5f && box.rx[i] <= 0.0f && box.ry[i] <= 0.0f;
		if (!native) appendShadowSpans(node, parentAlpha, r.box_shadow_alpha, shape, nullptr, box);
		else if (sharp) appendSharpShadowStrips(node, parentAlpha, r.box_shadow_alpha, shape, box);
		else if (!shadowContourInside(shape, box)) appendShadowRoundedRect(node, parentAlpha, r.box_shadow_alpha, shape, 0);
		return;
	}
	// Span bands cost a command per corner row, so they get fewer, wider bands.
	const int band = std::max(1, blur / (native ? 8 : 5));
	const ShadowContour core = offsetShadowContour(shape, static_cast<float>(-blur));
	const uint8_t coreAlpha = outerShadowAlphaAt(static_cast<float>(-blur), blur, r.box_shadow_alpha);
	if (!native) appendShadowSpans(node, parentAlpha, coreAlpha, core, nullptr, box);
	else if (!shadowContourInside(core, box)) appendShadowRoundedRect(node, parentAlpha, coreAlpha, core, 0);
	for (int d = -blur; d < blur; d += band) {
		const ShadowContour outer = offsetShadowContour(shape, static_cast<float>(d + band));
		const uint8_t alpha = outerShadowAlphaAt(d + band * 0.5f, blur, r.box_shadow_alpha);
		if (native) {
			if (!shadowContourInside(outer, box)) appendShadowRoundedRect(node, parentAlpha, alpha, outer, band);
		} else {
			const ShadowContour inner = offsetShadowContour(shape, static_cast<float>(d));
			appendShadowSpans(node, parentAlpha, alpha, outer, &inner, box);
		}
	}
}

void recordInsetBoxShadow(const Node &node, uint8_t parentAlpha)
{
	if (!(GEA_CSS_BOX_SHADOW ? rstyle(node.computedStyle()).box_shadow_inset : 0) || (GEA_CSS_BOX_SHADOW ? rstyle(node.computedStyle()).box_shadow_alpha : 0) == 0) return;
	const int x = node.layout.x;
	const int y = node.layout.y;
	const int w = node.layout.width;
	const int h = node.layout.height;
	if (w <= 0 || h <= 0) return;

	const int blur = std::max<int>(0, (GEA_CSS_BOX_SHADOW ? rstyle(node.computedStyle()).box_shadow_blur_radius : 0));
	if (blur == 0) {
		recordSharpInsetShadow(node, parentAlpha, insetShadowClip(node), (GEA_CSS_BOX_SHADOW ? rstyle(node.computedStyle()).box_shadow_spread : 0),
		                       (GEA_CSS_BOX_SHADOW ? rstyle(node.computedStyle()).box_shadow_offset_x : 0), (GEA_CSS_BOX_SHADOW ? rstyle(node.computedStyle()).box_shadow_offset_y : 0));
		return;
	}
	const int spread = std::max<int>(0, (GEA_CSS_BOX_SHADOW ? rstyle(node.computedStyle()).box_shadow_spread : 0));
	const int ox = (GEA_CSS_BOX_SHADOW ? rstyle(node.computedStyle()).box_shadow_offset_x : 0);
	const int oy = (GEA_CSS_BOX_SHADOW ? rstyle(node.computedStyle()).box_shadow_offset_y : 0);
	const uint8_t baseAlpha = (GEA_CSS_BOX_SHADOW ? rstyle(node.computedStyle()).box_shadow_alpha : 0);

	const int leftSolid = spread + std::max(0, ox);
	const int rightSolid = spread + std::max(0, -ox);
	const int topSolid = spread + std::max(0, oy);
	const int bottomSolid = spread + std::max(0, -oy);
	const int leftExtent = std::min(w / 2, leftSolid + blur);
	const int rightExtent = std::min(w / 2, rightSolid + blur);
	const int topExtent = std::min(h / 2, topSolid + blur);
	const int bottomExtent = std::min(h / 2, bottomSolid + blur);

	for (int d = 0; d < topExtent; ++d)
		appendInsetShadowBand(node, parentAlpha, x, y + d, w, 1, insetShadowAlphaAt(d, topSolid, blur, baseAlpha));
	for (int d = 0; d < bottomExtent; ++d)
		appendInsetShadowBand(node, parentAlpha, x, y + h - d - 1, w, 1, insetShadowAlphaAt(d, bottomSolid, blur, baseAlpha));
	for (int d = 0; d < leftExtent; ++d)
		appendInsetShadowBand(node, parentAlpha, x + d, y, 1, h, insetShadowAlphaAt(d, leftSolid, blur, baseAlpha));
	for (int d = 0; d < rightExtent; ++d)
		appendInsetShadowBand(node, parentAlpha, x + w - d - 1, y, 1, h, insetShadowAlphaAt(d, rightSolid, blur, baseAlpha));
}

#endif

void GEA_VIEW_HOT_SRAM_SECTION("view_renderer_transformed_bounds") ViewRenderer::transformedBounds(const Node &node, bool use_prev, int *x0, int *y0, int *x1, int *y1)
{
	const Node *n = &node;
	int x = use_prev ? n->layout.previous_x : n->layout.x;
	int y = use_prev ? n->layout.previous_y : n->layout.y;
	int w = use_prev ? n->layout.previous_width : n->layout.width;
	int h = use_prev ? n->layout.previous_height : n->layout.height;

	if (w <= 0 || h <= 0) {
		*x0 = x; *y0 = y; *x1 = x - 1; *y1 = y - 1;
		return;
	}

	// Hot fast path: a node with no RareStyle entry (rare_style < 0) has no local
	// transform/perspective/filter, so in a transform-free tree its current bounds are
	// exactly the layout box. In a transformed tree we must still walk ancestors:
	// otherwise plain children (for example a face label <span>) ignore their
	// transformed parent plane and paint as axis-aligned overlay text.
	if (!use_prev && n->computedStyle().rare_style < 0 && !ViewGeometry::anyTransformPresent()) {
		*x0 = x;
		*y0 = y;
		*x1 = x + w - 1;
		*y1 = y + h - 1;
		return;
	}

	int rotate = use_prev ? n->render.previous_transform_rotate : rstyle(n->computedStyle()).transform_rotate;

	auto expandForBlur = [&]() {
		// An outer box-shadow paints beyond the box as well.
		const int shadow = use_prev ? n->render.previous_box_shadow_extent : boxShadowExtent(n->computedStyle());
		*x0 -= shadow;
		*y0 -= shadow;
		*x1 += shadow;
		*y1 += shadow;
		const int radius = use_prev ? n->render.previous_filter_blur_radius : (GEA_CSS_FILTERS ? rstyle(n->computedStyle()).filter_blur_radius : 0);
		if (radius <= 0) return;
		const int extentX = std::max(1, radius) * 5;
		const int extentY = std::max(1, radius) * 5;
		*x0 -= extentX;
		*y0 -= extentY;
		*x1 += extentX;
		*y1 += extentY;
	};

	if ((rotate % 3600) == 0 && !ViewGeometry::hasTransformChain(node, use_prev)) {
		*x0 = x;
		*y0 = y;
		*x1 = x + w - 1;
		*y1 = y + h - 1;
		expandForBlur();
		return;
	}

	int16_t xs[4], ys[4];
	ViewGeometry::transformCorners(*n, use_prev, xs, ys);
	*x0 = *x1 = xs[0];
	*y0 = *y1 = ys[0];
	for (int i = 1; i < 4; i++) {
		if (xs[i] < *x0) *x0 = xs[i];
		if (xs[i] > *x1) *x1 = xs[i];
		if (ys[i] < *y0) *y0 = ys[i];
		if (ys[i] > *y1) *y1 = ys[i];
	}
	expandForBlur();
}

void GEA_VIEW_HOT_SRAM_SECTION("view_renderer_transformed_corners") ViewRenderer::transformedCorners(const Node &node, bool usePrevious, int16_t *xs, int16_t *ys)
{
	ViewGeometry::transformCorners(node, usePrevious, xs, ys);
}

void GEA_VIEW_HOT_SRAM_SECTION("view_renderer_transformed_point") ViewRenderer::transformedPoint(const Node &node, bool usePrevious, float x, float y, float z, int16_t *outX, int16_t *outY)
{
	ViewGeometry::transformPoint(node, usePrevious, x, y, z, outX, outY);
}

// Whether a transformed ancestor hides the subtree: a hidden back face, or a
// zero scale, whose matrix cannot be inverted and renders nothing (CSS
// Transforms 2, 7). A zero z scale hides only a box outside a 3D rendering
// context: inside one browsers paint the flattened subtree (the rig's
// transform-scale-z control, a preserve-3d box under a perspective parent).
bool ViewRenderer::backfaceSubtreeHidden(const Node &node)
{
	const auto &state = treeState();
	for (int id = ViewGeometry::nodeIndex(node); id >= 0 && id < state.nodeCount; id = state.nodes[id].parent) {
		const auto &ancestor = state.nodes[id];
		if (!ViewGeometry::hasTransformableBox(ancestor)) continue;
		const RareStyle &rs = rstyle(ancestor.computedStyle());
		if (rs.scale_x == 0 || rs.scale_y == 0 || rs.transform_scale_x == 0 || rs.transform_scale_y == 0) return true;
		if ((rs.scale_z == 0 || rs.transform_scale_z == 0) && !preserves3D(ancestor.computedStyle())) {
			const int parent = ancestor.parent;
			const bool context = parent >= 0 && parent < state.nodeCount &&
			    (preserves3D(state.nodes[parent].computedStyle()) || rstyle(state.nodes[parent].computedStyle()).perspective > 0);
			if (!context) return true;
		}
		if (ancestor.computedStyle().backface_hidden && !preserves3D(ancestor.computedStyle()) && ViewGeometry::backFacing(ancestor))
			return true;
	}
	return false;
}

void GEA_VIEW_HOT_SRAM_SECTION("view_renderer_transformed_rect_corners") ViewRenderer::transformedRectCorners(const Node &node, bool usePrevious, int x, int y, int w, int h, int16_t *xs, int16_t *ys,
                                          int16_t *xs8, int16_t *ys8)
{
	ViewGeometry::transformRectCorners(node, usePrevious, x, y, w, h, xs, ys, xs8, ys8);
}

gea::host::DOMRect NodeHandle::getBoundingClientRect() const
{
	if (!isConnected()) return gea::host::DOMRect::create();
	auto &tree = Tree::instance();
	tree.flushLayoutFor(id());
	if (!valid()) return gea::host::DOMRect::create();

	int remaining = tree.nodeCount();
	for (int ancestor = id(); ancestor >= 0 && ancestor < tree.nodeCount() && remaining-- > 0;
	     ancestor = tree.node(ancestor).parent) {
		// A `<window>` root is `display: none` only to the tree around it; its
		// subtree is laid out as its own root and its boxes are window-relative.
		if (tree.isDetachedRoot(ancestor)) break;
		if (tree.node(ancestor).computedStyle().display == kDisplayNone)
			return gea::host::DOMRect::create();
	}
	const auto &node = tree.node(id());
	const auto &box = node.layout;
	if (!ViewGeometry::hasTransformChain(node, false))
		return gea::host::DOMRect::create(box.x, box.y, box.width, box.height);

	const auto projector = ViewGeometry::prepareProjector(node);
	const auto topLeft = ViewGeometry::projectPoint(projector, box.x, box.y, 0);
	const auto topRight = ViewGeometry::projectPoint(projector, box.x + box.width, box.y, 0);
	const auto bottomLeft = ViewGeometry::projectPoint(projector, box.x, box.y + box.height, 0);
	const auto bottomRight = ViewGeometry::projectPoint(projector, box.x + box.width, box.y + box.height, 0);
	const auto [left, right] = std::minmax({topLeft.x, topRight.x, bottomLeft.x, bottomRight.x});
	const auto [top, bottom] = std::minmax({topLeft.y, topRight.y, bottomLeft.y, bottomRight.y});
	return gea::host::DOMRect::create(left, top, right - left, bottom - top);
}

int GEA_VIEW_HOT_SRAM_SECTION("view_renderer_transformed_depth") ViewRenderer::transformedDepth(const Node &node, bool usePrevious)
{
	return ViewGeometry::averageDepth(node, usePrevious);
}

bool ViewRenderer::frontOfParentPlane(const Node &node, int *x0, int *y0, int *x1, int *y1)
{
	const auto &state = treeState();
	if (node.parent < 0 || node.parent >= state.nodeCount) return false;
	const Node &parent = state.nodes[node.parent];
	const ComputedStyle &ps = parent.computedStyle();
	if (!preserves3D(ps) || !ViewGeometry::hasTransformableBox(node) || !ViewGeometry::hasTransformableBox(parent) ||
	    !ps.has_bg || ps.bg_alpha != 255 || ps.opacity != 255 || node.layout.width <= 0 || node.layout.height <= 0)
		return false;
	// The context root: depth is compared before its flat parent flattens it,
	// which must leave positions as they are for them to be screen positions.
	int root = node.parent;
	while (state.nodes[root].parent >= 0 && preserves3D(state.nodes[state.nodes[root].parent].computedStyle())) root = state.nodes[root].parent;
	if (state.nodes[root].parent >= 0 && ViewGeometry::hasTransformChain(state.nodes[state.nodes[root].parent], false)) return false;
	// Positions before perspective are screen positions only without it.
	if (ViewGeometry::nearestPerspectiveNode(node, false) >= 0) return false;
	auto place = [&](const Node &box, float x, float y) {
		ViewGeometry::Point3 p{x, y, 0.0f};
		for (int id = ViewGeometry::nodeIndex(box); id >= 0 && id < state.nodeCount; id = state.nodes[id].parent) {
			ViewGeometry::applyNodeTransform(state.nodes[id], false, p);
			if (id == root) break;
		}
		return p;
	};
	// Each plane's depth as a function of screen position: z = a x + b y + c.
	struct Plane { double a, b, c; bool valid; };
	auto plane = [&](const Node &box) {
		const float x = box.layout.x, y = box.layout.y;
		const auto p0 = place(box, x, y);
		const auto p1 = place(box, x + box.layout.width, y);
		const auto p2 = place(box, x, y + box.layout.height);
		const double ux = p1.x - p0.x, uy = p1.y - p0.y, uz = p1.z - p0.z;
		const double vx = p2.x - p0.x, vy = p2.y - p0.y, vz = p2.z - p0.z;
		const double det = ux * vy - uy * vx;
		if (std::fabs(det) < 1e-3) return Plane{0, 0, 0, false};
		const double a = (uz * vy - uy * vz) / det, b = (ux * vz - uz * vx) / det;
		return Plane{a, b, p0.z - a * p0.x - b * p0.y, true};
	};
	const Plane child = plane(node), back = plane(parent);
	if (!child.valid || !back.valid) return false;
	const double da = child.a - back.a, db = child.b - back.b, dc = child.c - back.c;
	constexpr double kFlat = 1e-4;
	*x0 = *y0 = -16384;
	*x1 = *y1 = 16383;
	if (std::fabs(da) < kFlat && std::fabs(db) < kFlat) return false;
	if (std::fabs(db) < kFlat * std::fabs(da)) {
		const double cross = -dc / da;
		if (da > 0) *x0 = static_cast<int>(std::ceil(cross));
		else *x1 = static_cast<int>(std::floor(cross)) - 1;
		return true;
	}
	if (std::fabs(da) < kFlat * std::fabs(db)) {
		const double cross = -dc / db;
		if (db > 0) *y0 = static_cast<int>(std::ceil(cross));
		else *y1 = static_cast<int>(std::floor(cross)) - 1;
		return true;
	}
	return false;
}

bool ViewRenderer::isTransformableBox(const Node &node)
{
	return ViewGeometry::hasTransformableBox(node);
}

bool GEA_VIEW_HOT_SRAM_SECTION("view_renderer_any_transform_active") ViewRenderer::anyTransformActive()
{
	return ViewGeometry::anyTransformPresent();
}

bool ViewRenderer::overflowClipShape(const Node &node, OverflowClipShape &out)
{
	int x, y, w, h;
	overflowClipBounds(node, x, y, w, h);
	const bool transformed = ViewGeometry::hasTransformChain(node, false);
	// Clip commands carry int16 rects. Past that range the saturated rect
	// clips exactly as much: no screen reaches beyond it. A transformed clip
	// takes its rect from the projected corners instead.
	if (!transformed) saturateRect16(x, y, w, h);
	out = OverflowClipShape{};
	out.x = x;
	out.y = y;
	out.w = w;
	out.h = h;
#if !GEA_CSS_SHAPED_CLIPS
	// Every clip is a rectangle; a transformed box clips nothing.
	return !transformed;
#else
	// The common clip, an untransformed box without rounded corners, is a
	// rectangle and leaves here: replay asks for this shape in its inner loops.
	if (!transformed && !hasAnyRadius(node)) return true;
	const auto &s = node.computedStyle();
	// A clip open on one axis stays a rectangle; a transformed one clips nothing.
	if (!overflowX(s) || !overflowY(s)) return !transformed;
	// The padding edge is rounded with the outer radii less the border widths.
	const int border[4] = {boxInset(s, 0) - s.padding[0], boxInset(s, 1) - s.padding[1],
	                       boxInset(s, 2) - s.padding[2], boxInset(s, 3) - s.padding[3]};
	int16_t rx8[4]{};
	int16_t ry8[4]{};
	if (hasAnyRadius(node)) resolvedBorderRadii8(node, rx8, ry8);
	bool rounded = false;
	for (int i = 0; i < 4; ++i) {
		out.rx8[i] = static_cast<int16_t>(std::max(0, rx8[i] - 8 * border[i == 0 || i == 3 ? 3 : 1]));
		out.ry8[i] = static_cast<int16_t>(std::max(0, ry8[i] - 8 * border[i < 2 ? 0 : 2]));
		rounded |= out.rx8[i] > 0 && out.ry8[i] > 0;
	}
	if (!transformed && !rounded) return true;
	out.lx = static_cast<int16_t>(x);
	out.ly = static_cast<int16_t>(y);
	out.lw = static_cast<int16_t>(w);
	out.lh = static_cast<int16_t>(h);
	if (transformed) {
		ViewGeometry::transformRectCorners(node, false, x, y, w, h, out.qx, out.qy);
		// A perspective projection is not a parallelogram; keep it unclipped.
		if (std::abs(out.qx[0] + out.qx[2] - out.qx[1] - out.qx[3]) > 1 ||
		    std::abs(out.qy[0] + out.qy[2] - out.qy[1] - out.qy[3]) > 1) return false;
		// A translation moves the box whole. Its local box is then where it lands,
		// and replay clips it as an untransformed box, with the cached corner masks.
		if (out.qx[0] == out.qx[3] && out.qx[1] == out.qx[2] && out.qy[0] == out.qy[1] && out.qy[2] == out.qy[3] &&
		    out.qx[1] - out.qx[0] == w && out.qy[3] - out.qy[0] == h) {
			out.lx = out.qx[0];
			out.ly = out.qy[0];
		}
		int bx0, by0, bx1, by1;
		boundsFromCorners(out.qx, out.qy, &bx0, &by0, &bx1, &by1);
		out.x = bx0;
		out.y = by0;
		out.w = bx1 - bx0 + 1;
		out.h = by1 - by0 + 1;
	} else {
		const int16_t right = static_cast<int16_t>(x + w), bottom = static_cast<int16_t>(y + h);
		out.qx[0] = out.qx[3] = static_cast<int16_t>(x);
		out.qx[1] = out.qx[2] = right;
		out.qy[0] = out.qy[1] = static_cast<int16_t>(y);
		out.qy[2] = out.qy[3] = bottom;
	}
	out.shaped = true;
	return true;
#endif
}

bool ViewRenderer::recordClipBegin(const Node &node)
{
	const Node *n = &node;
	if (!isViewLikeNodeType(n->type) || n->computedStyle().overflow == 0) return 0;
	if (n->first_child < 0) return 0;

	OverflowClipShape shape;
	if (!overflowClipShape(node, shape)) return 0;
	DisplayCommand *cmd = DisplayList::instance().append();
	if (cmd) {
		cmd->type = DisplayCommandType::PushClip;
		cmd->bx = cmd->clip.x = static_cast<int16_t>(shape.x);
		cmd->by = cmd->clip.y = static_cast<int16_t>(shape.y);
		cmd->bw = cmd->clip.w = static_cast<int16_t>(shape.w);
		cmd->bh = cmd->clip.h = static_cast<int16_t>(shape.h);
		cmd->clip.nodeId = static_cast<int16_t>(&node - Tree::instance().nodes());
		cmd->clip.shaped = shape.shaped ? 1 : 0;
#if GEA_CSS_SHAPED_CLIPS
		for (int i = 0; i < 4; ++i) {
			cmd->clip.qx[i] = shape.qx[i];
			cmd->clip.qy[i] = shape.qy[i];
			cmd->clip.rx8[i] = shape.rx8[i];
			cmd->clip.ry8[i] = shape.ry8[i];
		}
		cmd->clip.lx = shape.lx;
		cmd->clip.ly = shape.ly;
		cmd->clip.lw = shape.lw;
		cmd->clip.lh = shape.lh;
#endif
	}
	return 1;
}

int ViewRenderer::scrollMaxX(const Node &node)
{
#if GEA_CSS_SCROLLING
	if (node.type == NodeType::VirtualList) return 0;
	int max_x = node.layout.scroll_content_width - node.layout.width;
	return max_x > 0 ? max_x : 0;
#else
	(void)node; return 0;
#endif
}

int ViewRenderer::scrollMaxY(const Node &node)
{
#if GEA_CSS_SCROLLING
	if (node.type == NodeType::VirtualList) {
		const int id = static_cast<int>(&node - Tree::instance().nodes());
		return VirtualListRenderer::scrollMaxY(id);
	}
	int max_y = node.layout.scroll_content_height - node.layout.height;
	return max_y > 0 ? max_y : 0;
#else
	(void)node; return 0;
#endif
}

void ViewRenderer::recordClipEnd(const Node &node)
{
	const Node *n = &node;
	DisplayCommand *cmd = DisplayList::instance().append();
	if (!cmd) return;
	cmd->type = DisplayCommandType::PopClip;
	cmd->bx = n->layout.x;
	cmd->by = n->layout.y;
	cmd->bw = n->layout.width;
	cmd->bh = n->layout.height;
	cmd->clip.nodeId = static_cast<int16_t>(&node - Tree::instance().nodes());
}

int ViewRenderer::canvasBackgroundSource()
{
	const auto &state = treeState();
	const int root = state.mountedRoot;
	if (root < 0 || root >= state.nodeCount || !isDocumentCanvasRoot(state.nodes[root])) return -1;
	const Node &html = state.nodes[root];
	// CSS Backgrounds: a transparent root with no images takes the first
	// direct body's background. Its used background is then transparent.
	if (!(GEA_CSS_CONTAINMENT ? rstyle(html.computedStyle()).containment : 0) && (!html.computedStyle().has_bg || html.computedStyle().bg_alpha == 0) && !styleHasBackgroundImage(html.computedStyle())) {
		for (int child = html.first_child; child >= 0; child = state.nodes[child].next_sibling)
			if (std::string_view(tagFromId(state.nodes[child].tag_id)) == "body")
				return (GEA_CSS_CONTAINMENT ? rstyle(state.nodes[child].computedStyle()).containment : 0) ? root : child;
	}
	return root;
}

bool paintsOnlyBackgroundColor(const Node &node)
{
	const ComputedStyle &s = node.computedStyle();
	if (!s.has_bg || styleHasBackgroundImage(s) || hasAnyBorder(s) || hasAnyRadius(node)) return false;
	const RareStyle &r = rstyle(s);
	if (r.box_shadow_alpha || r.box_shadow_blur_radius) return false;
	if (StyleValues::backgroundClip(s, r.bg_image_layer_count - 1) == 3) return false;
	return !ViewGeometry::hasTransformChain(node, false);
}

// A split inline (splitDecoratedInline in layout.cpp) paints its fragments
// instead of one box: each fragment's background colour and solid border,
// open on its split sides.
bool recordInlineParts(const Node &node, uint8_t parentAlpha)
{
	const NodeRareData *rare = rareDataFor(ViewGeometry::nodeIndex(node));
	if (!rare || rare->inlineParts.empty() || ViewGeometry::hasTransformChain(node, false)) return false;
	for (const auto &part : rare->inlineParts) {
		const int x = node.layout.x + part.x, y = node.layout.y + part.y, w = part.width, h = part.height;
		if (w <= 0 || h <= 0) continue;
		if (node.computedStyle().has_bg && node.computedStyle().bg_alpha > 0)
			appendFillRectWithAlpha(x, y, w, h, node.computedStyle().bg_color, node.computedStyle().bg_alpha, parentAlpha, x, y, w, h);
		// Horizontal edges own the corners, as for an unsplit box.
		const int top = part.sides & 1 ? std::min(computedBorderWidth(node.computedStyle(), 0), h) : 0;
		const int bottom = part.sides & 4 ? std::min(computedBorderWidth(node.computedStyle(), 2), h - top) : 0;
		for (int side = 0; side < 4; ++side) {
			const int width = computedBorderWidth(node.computedStyle(), side);
			if (!(part.sides & (1 << side)) || width <= 0 || borderPaintAlpha(node.computedStyle(), side) == 0) continue;
			int sx = x, sy = y + top, sw = std::min(width, w), sh = h - top - bottom;
			if (side == 0 || side == 2) { sx = x; sw = w; sy = side ? y + h - bottom : y; sh = side ? bottom : top; }
			else if (side == 1) sx = x + w - sw;
			if (sw > 0 && sh > 0)
				appendFillRectWithAlpha(sx, sy, sw, sh, borderPaintColor(node.computedStyle(), side), borderPaintAlpha(node.computedStyle(), side), parentAlpha, sx, sy, sw, sh);
		}
	}
	return true;
}

#if GEA_CSS_BORDER_IMAGE
// An edge that would need more tiles than this stretches its part instead,
// which bounds a box at 4 * 16 + 5 commands.
constexpr int kBorderImageMaxTiles = 16;

// border-image (CSS Backgrounds 3, section 6): the source, sized to the border
// image area, is cut by the slices into nine parts drawn over the border image
// widths. A gradient part is its gradient box scaled so the slice lands on the
// tile; the command's bounds are the tile and the replay clips to them, so a
// tile is one command. Single precision throughout: the board has no double
// FPU. The caller checks border_image_source before calling.
bool recordBorderImage(const Node &node)
{
	const auto *source = StyleValues::borderImageSource(node.computedStyle());
	if (!source || ViewGeometry::hasTransformChain(node, false)) return false;
	const auto slice = StyleValues::borderImageSides(node.computedStyle(), 0);
	const auto widths = StyleValues::borderImageSides(node.computedStyle(), 1);
	const auto outset = StyleValues::borderImageSides(node.computedStyle(), 2);
	const int repeat = rstyle(node.computedStyle()).border_image_repeat;
	float border[4], out[4];
	for (int i = 0; i < 4; ++i) {
		border[i] = static_cast<float>(computedBorderWidth(node.computedStyle(), i));
		out[i] = outset.kind[i] == 1 ? outset.value[i] : outset.value[i] * border[i];
	}
	const float ax = static_cast<float>(node.layout.x) - out[3], ay = static_cast<float>(node.layout.y) - out[0];
	const float aw = static_cast<float>(node.layout.width) + out[1] + out[3];
	const float ah = static_cast<float>(node.layout.height) + out[0] + out[2];
	if (aw <= 0.0f || ah <= 0.0f) return true;
	// A gradient has no natural size: the image is the border image area, and
	// auto widths fall back to the border widths.
	float s[4], w[4];
	for (int i = 0; i < 4; ++i) {
		const float size = i % 2 ? aw : ah;
		s[i] = std::min(size, slice.kind[i] == 2 ? slice.value[i] * size / 100.0f : slice.value[i]);
		w[i] = widths.kind[i] == 0 ? widths.value[i] * border[i] : widths.kind[i] == 1 ? widths.value[i] :
		    widths.kind[i] == 2 ? widths.value[i] * size / 100.0f : border[i];
	}
	const float fit = std::min({1.0f, w[1] + w[3] > aw ? aw / (w[1] + w[3]) : 1.0f, w[0] + w[2] > ah ? ah / (w[0] + w[2]) : 1.0f});
	for (float &v : w) v *= fit;
	const float dx[4] = {ax, ax + w[3], ax + aw - w[1], ax + aw}, dy[4] = {ay, ay + w[0], ay + ah - w[2], ay + ah};
	const float sx[4] = {0.0f, s[3], aw - s[1], aw}, sy[4] = {0.0f, s[0], ah - s[2], ah};
	// A part's scale along the tiled axis, from the edge it follows.
	auto factor = [](float first, float firstSlice, float second, float secondSlice) {
		if (firstSlice > 0.0f && first > 0.0f) return first / firstSlice;
		return secondSlice > 0.0f && second > 0.0f ? second / secondSlice : 1.0f;
	};
	// Tile origins and size along one axis of a part.
	struct Tiles { float start, size, step; int count; };
	auto tile = [](int mode, float d0, float d1, float size) -> Tiles {
		const float span = d1 - d0;
		if (mode == 0 || size <= 0.0f || span > size * static_cast<float>(kBorderImageMaxTiles)) return {d0, span, span, 1};
		if (mode == 2) {
			const int n = std::max(1, static_cast<int>(std::lround(span / size)));
			return {d0, span / static_cast<float>(n), span / static_cast<float>(n), n};
		}
		if (mode == 3) {
			const int n = static_cast<int>(span / size);
			const float gap = n ? (span - static_cast<float>(n) * size) / static_cast<float>(n + 1) : 0.0f;
			return {d0 + gap, size, size + gap, n};
		}
		const float first = d0 + (span - size) * 0.5f - std::ceil((span - size) * 0.5f / size) * size;
		return {first, size, size, static_cast<int>(std::ceil((d1 - first) / size))};
	};
	for (int row = 0; row < 3; ++row) for (int col = 0; col < 3; ++col) {
		if (row == 1 && col == 1 && !slice.fill) continue;
		const float dw = dx[col + 1] - dx[col], dh = dy[row + 1] - dy[row];
		const float sw = sx[col + 1] - sx[col], sh = sy[row + 1] - sy[row];
		if (dw <= 0.0f || dh <= 0.0f || sw <= 0.0f || sh <= 0.0f) continue;
		const float kx = col != 1 ? dw / sw : row == 1 ? factor(w[0], s[0], w[2], s[2]) : dh / sh;
		const float ky = row != 1 ? dh / sh : col == 1 ? factor(w[3], s[3], w[1], s[1]) : dw / sw;
		const Tiles tx = col == 1 ? tile(repeat & 3, dx[1], dx[2], sw * kx) : Tiles{dx[col], dw, dw, 1};
		const Tiles ty = row == 1 ? tile(repeat >> 2, dy[1], dy[2], sh * ky) : Tiles{dy[row], dh, dh, 1};
		const float gx = tx.size / sw, gy = ty.size / sh;
		const long vw = std::lround(aw * gx), vh = std::lround(ah * gy);
		for (int j = 0; j < ty.count; ++j) for (int i = 0; i < tx.count; ++i) {
			const float t0 = tx.start + static_cast<float>(i) * tx.step, u0 = ty.start + static_cast<float>(j) * ty.step;
			const int cx0 = std::lround(std::max(t0, dx[col])), cx1 = std::lround(std::min(t0 + tx.size, dx[col + 1]));
			const int cy0 = std::lround(std::max(u0, dy[row])), cy1 = std::lround(std::min(u0 + ty.size, dy[row + 1]));
			if (cx1 <= cx0 || cy1 <= cy0) continue;
			const long vx = std::lround(t0 - sx[col] * gx), vy = std::lround(u0 - sy[row] * gy);
			if (std::max({std::labs(vx), std::labs(vy), vx + vw, vy + vh}) > 32000) continue;
			auto *paint = appendLinearGradientRectRaw(node, vx, vy, vw, vh, source->from, source->mid, source->to,
			    source->midStop, source->toStop, source->angle, source->fromAlpha, source->midAlpha, source->toAlpha, source->hasMid);
			if (!paint) return true;
			paint->gradient.tl = paint->gradient.tr = paint->gradient.br = paint->gradient.bl = 0;
			paint->gradient.boundsClip = 1;
			paint->bx = cx0; paint->by = cy0; paint->bw = cx1 - cx0; paint->bh = cy1 - cy0;
		}
	}
	return true;
}
#endif

void GEA_VIEW_HOT_SRAM_SECTION("view_renderer_record_box") ViewRenderer::recordBox(const Node &node, uint8_t parentAlpha)
{
	const Node *n = &node;
	int x = n->layout.x;
	int y = n->layout.y;
	int w = n->layout.width;
	int h = n->layout.height;
	const int canvasSource = canvasBackgroundSource();
	const bool canvasRoot = isDocumentCanvasRoot(node);
	if (canvasRoot && canvasSource >= 0) {
		const auto &state = treeState();
		const auto &source = state.nodes[canvasSource].computedStyle();
		if (source.display != 1 && source.has_bg && source.bg_alpha > 0)
			appendFillRectWithAlpha(0, 0, state.mountedWidth, state.mountedHeight,
			    source.bg_color, source.bg_alpha, parentAlpha, 0, 0, state.mountedWidth, state.mountedHeight);
		if (source.display != 1) {
			const auto &imageSource = state.nodes[canvasSource];
			if (!recordPlacedBackgrounds(node, imageSource, true)) {
				if (source.bg_fill == 1) recordLinearGradientBackground(imageSource, parentAlpha);
				recordRadialGradientBackground(imageSource); recordOverlayLinearGradientBackground(imageSource);
			}
			recordBackgroundGrid(imageSource, parentAlpha);
		}
	}
	if (w <= 0 || h <= 0) return;
	// A text run wrapped across its paragraph's line boxes has a box spanning
	// every line's full width. Its background colour -- or that of the <span>
	// around it, which then paints nothing else (FlexLayoutPass::
	// paintsOnlyLineBackground) -- is painted line by line by TextRenderer::record.
	if (n->render.inline_fragmented &&
	    (n->type == NodeType::View || (n->type == NodeType::Text && paintsOnlyBackgroundColor(*n))))
		return;
	if (recordInlineParts(*n, parentAlpha)) return;
#if GEA_CSS_BOX_SHADOW
	if (rstyle(n->computedStyle()).box_shadow_alpha) recordOuterBoxShadow(*n, parentAlpha);
#endif
	bool borderOnGradientEdge = false;

	if (n->computedStyle().has_bg) {
		// The color is the bottom layer; image longhands never replace it.
		if (n->computedStyle().bg_alpha > 0 && !canvasRoot &&
		    (canvasSource < 0 || &treeState().nodes[canvasSource] != n)) {
			const int clip = StyleValues::backgroundClip(n->computedStyle(), rstyle(n->computedStyle()).bg_image_layer_count - 1);
			// border-area text: the border area, then the box under the text below.
			if (clip == 5) recordBorderAreaFill(*n, parentAlpha);
			TextBackgroundClipScope textClip(*n, clip);
			if (clip == 1 || clip == 2) {
				recordTransformedRoundedRectFill(*n, parentAlpha, clip);
			} else if (clip == 4) {
				recordBorderAreaFill(*n, parentAlpha);
			} else if (ViewGeometry::hasTransformChain(*n, false)) {
				int16_t xs[4], ys[4];
				int bx0, by0, bx1, by1;
				ViewRenderer::transformedBounds(*n, false, &bx0, &by0, &bx1, &by1);
				if (hasAnyRadius(*n)) {
					recordTransformedRoundedRectFill(*n, parentAlpha);
				} else {
					ViewGeometry::transformCorners(*n, false, xs, ys);
					appendFillQuadWithAlpha(xs, ys, n->computedStyle().bg_color, n->computedStyle().bg_alpha, parentAlpha,
					                        bx0, by0, bx1 - bx0 + 1, by1 - by0 + 1,
					                        x, y, w, h, true);
				}
			} else {
				if (hasAnyRadius(*n)) {
					if (!appendResolvedCircularRoundedRectWithAlpha(*n, parentAlpha))
						recordTransformedRoundedRectFill(*n, parentAlpha);
				} else {
					appendFillRectWithAlpha(x, y, w, h, n->computedStyle().bg_color, n->computedStyle().bg_alpha, parentAlpha, x, y, w, h);
				}
			}
		}
		if (!canvasRoot && (canvasSource < 0 || &treeState().nodes[canvasSource] != n)) {
			if (!recordPlacedBackgrounds(*n, *n, false)) {
				if (n->computedStyle().bg_fill == 1) {
					recordLinearGradientLayer(*n, StyleValues::backgroundClip(n->computedStyle(), rstyle(n->computedStyle()).bg_gradient_layer), [&] {
						recordLinearGradientBackground(*n, parentAlpha);
						borderOnGradientEdge = ViewGeometry::hasTransformChain(*n, false) && gradientEdgeCarriesBorder(*n);
					}, [&] { return appendLinearGradientRectRaw(*n, x, y, w, h); });
				}
				// Each layer's flag first: a colour-only box makes no clip lookups.
				if (rstyle(n->computedStyle()).bg_radial_gradient) {
					TextBackgroundClipScope textClip(*n, StyleValues::backgroundClip(n->computedStyle(), rstyle(n->computedStyle()).bg_radial_gradient_layer));
					recordRadialGradientBackground(*n);
				}
				if (rstyle(n->computedStyle()).bg_overlay_gradient) {
					recordLinearGradientLayer(*n, StyleValues::backgroundClip(n->computedStyle(), rstyle(n->computedStyle()).bg_overlay_gradient_layer),
					    [&] { recordOverlayLinearGradientBackground(*n); }, [&] { return appendOverlayLinearGradientRectRaw(*n, x, y, w, h); });
				}
			}
			recordBackgroundGrid(*n, parentAlpha);
		}
	}

#if GEA_CSS_BOX_SHADOW
	recordInsetBoxShadow(*n, parentAlpha);
#endif
#if GEA_CSS_BORDER_IMAGE
	// A painted border image replaces the border styles. The handle check is
	// one rare-style byte; a box without border-image pays nothing more.
	if (rstyle(n->computedStyle()).border_image_source && recordBorderImage(*n)) return;
#endif

	if (uniformBorderWidth(n->computedStyle()) > 0 && !hasBorderRelief(n->computedStyle()) && !hasSideBorder(n->computedStyle()) && !borderColorsDiffer(n->computedStyle()) && !borderIsSameOpaqueSolidBackground(*n, parentAlpha)) {
		if (ViewGeometry::hasTransformChain(*n, false)) {
			if (isFullyRoundedShape(*n)) recordTransformedEllipseStroke(*n, parentAlpha);
			else if (!borderOnGradientEdge) recordTransformedBorderRing(*n, parentAlpha);
		} else {
			appendStrokeWithAlpha(*n, parentAlpha);
		}
	}
	appendSideBordersWithAlpha(*n, parentAlpha);
}

void ViewRenderer::recordScrollbar(const Node &node)
{
#if GEA_CSS_SCROLLING
	const Node *n = &node;
	if (!isViewLikeNodeType(n->type) || (n->type != NodeType::VirtualList && !scrollsOverflowY(n->computedStyle()))) return;
	if (n->layout.height <= 0 || n->layout.scroll_content_height <= n->layout.height) return;

	int track_h = n->layout.height - 12;
	if (track_h < 24) return;

	int thumb_h = (n->layout.height * track_h) / n->layout.scroll_content_height;
	if (thumb_h < 24) thumb_h = 24;
	if (thumb_h > track_h) thumb_h = track_h;

	int max_scroll = n->layout.scroll_content_height - n->layout.height;
	int thumb_y = n->layout.y + 6;
	if (max_scroll > 0)
		thumb_y += (n->layout.scroll_y * (track_h - thumb_h)) / max_scroll;

	DisplayCommand *cmd = DisplayList::instance().append();
	if (!cmd) return;
	cmd->type = DisplayCommandType::FillRoundedRect;
	// LVGL's default-theme scrollbar (lv_theme_default.c): a grey (palette
	// main, #9E9E9E) pill 5 dpx wide, 7 dpx in from the edge, at 40% opacity --
	// 4 px and 6 px at the 130 dpi this geometry already follows (track pad 6).
	cmd->bx = n->layout.x + n->layout.width - 6 - 4;
	cmd->by = thumb_y;
	cmd->bw = 4;
	cmd->bh = thumb_h;
	cmd->fillRoundedRect.x = cmd->bx;
	cmd->fillRoundedRect.y = cmd->by;
	cmd->fillRoundedRect.w = cmd->bw;
	cmd->fillRoundedRect.h = cmd->bh;
	cmd->fillRoundedRect.tl = 2;
	cmd->fillRoundedRect.tr = 2;
	cmd->fillRoundedRect.br = 2;
	cmd->fillRoundedRect.bl = 2;
	// The thumb is replayed on its own (replayScrollbarThumbsInRegion), outside
	// any alpha scope, so the 40% is blended here against the background the
	// thumb stands on: the nearest opaque background up the ancestor chain.
	// Command colours are panel-order natives: build them through the one
	// authoring conversion (nativeFromRrggbbaa), which applies the panel
	// byte-swap and narrows to the board's native_t on grayscale panels.
	using gea::framework::graphics::pixel::nativeFromRrggbbaa;
	auto under = nativeFromRrggbbaa(0xFFFFFFFFu);
	{
		const auto &state = treeState();
		for (int a = static_cast<int>(n - state.nodes); a >= 0; a = state.nodes[a].parent) {
			const auto &style = state.nodes[a].computedStyle();
			if (style.has_bg && style.bg_alpha == 255) { under = style.bg_color; break; }
			if (state.nodes[a].parent < 0) {
				const int source = canvasBackgroundSource();
				if (source >= 0 && state.nodes[source].computedStyle().has_bg && state.nodes[source].computedStyle().bg_alpha == 255)
					under = state.nodes[source].computedStyle().bg_color;
			}
		}
	}
	cmd->fillRoundedRect.color = gea::framework::graphics::pixel::blendNative(nativeFromRrggbbaa(0x9E9E9EFFu), under, 102);
	DisplayList::instance().noteScrollbarBox(static_cast<int>(n - treeState().nodes), cmd->bx, cmd->by, cmd->bw, cmd->bh);
#else
	(void)node;
#endif
}

}  // namespace gea::embedded::ui
