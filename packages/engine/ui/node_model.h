// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "pixel.h"
#include "css_features.h"
#include "renderer_features.h"
#include "node_text.h"
#include "node_features.h"

#include <algorithm>
#include <cstdint>
#include <cstddef>
#include <deque>
#include <string>
#include <type_traits>

namespace gea::embedded::ui {

// Style colours are stored in this board's native pixel format (pixel::native_t —
// RGB565 on esp32/geaos, RGBA8888 on iOS). Colours are born native: the CSS parser
// and geatsc fold both produce native_t, so nothing downstream converts.
using style_color_t = gea::framework::graphics::pixel::native_t;

// Per-node TreeState arrays scale linearly with this: sizeof(TreeState) is
// ~318 B/node, so 512 nodes = ~159 KB. That is designed to live in PSRAM (see
// treeState() in tree_state.cpp). A PSRAM-less board — the ESP32-C3 Xteink X3 —
// cannot host a 159 KB monolith in its largest ~113 KB SRAM bank, so it lowers
// this via -DGEA_EMBEDDED_MAX_NODES. The define is applied through the target's
// GEA_EMBEDDED_TARGET_COMPILE_DEFINITIONS, which reaches every framework TU (the
// framework is compiled per-app), so sizeof(TreeState) stays consistent across
// the whole link — an inconsistent value here would be silent memory corruption.
#ifndef GEA_EMBEDDED_MAX_NODES
#define GEA_EMBEDDED_MAX_NODES 512
#endif
inline constexpr int kMaxNodes = GEA_EMBEDDED_MAX_NODES;
inline constexpr int kUnset = -32768;
// Pixel position offsets (top/right/bottom/left) are int16 on every node, but a
// <virtual-list> places its recycled rows at index * rowHeight, which passes
// 32767 px within a few hundred rows. Setters store an out-of-range offset
// modulo 65535 into [-32767, 32767] (kUnset is never produced from a real
// offset; kUnset itself passes through as "not set"), and readers of a
// list's slots unwrap it to the value nearest the list's visible window: slots
// always sit within a few screens of it, far inside +/-32767.
inline constexpr int kPositionPxPeriod = 65535;
// The wrap and the unwrap are rare (only a <virtual-list> scrolled past 32767
// px produces one) and need 64-bit division, a library call on Xtensa: keep
// them out of line so the common in-range store and read stay a compare.
inline int16_t encodePositionPxWrapped(int value)
{
	int wrapped = static_cast<int>((static_cast<long long>(value) + 32767) % kPositionPxPeriod);
	if (wrapped < 0) wrapped += kPositionPxPeriod;
	return static_cast<int16_t>(wrapped - 32767);
}
inline int16_t encodePositionPx(int value)
{
	if (__builtin_expect(value >= kUnset && value <= 32767, 1)) return static_cast<int16_t>(value);  // kUnset passes through
	return encodePositionPxWrapped(value);
}
inline int decodePositionPxFar(int stored, long long distance)
{
	long long periods = distance / kPositionPxPeriod;
	if (distance < 0 && distance % kPositionPxPeriod != 0) periods -= 1;
	return static_cast<int>(stored + periods * kPositionPxPeriod);
}
// The value congruent to `stored` (mod 65535) nearest `reference`. Live slots
// sit within a screen or two of the window, so the answer is almost always
// within one period of `stored`; only a longer jump takes the division.
inline int decodePositionPxNear(int stored, int reference)
{
	const long long distance = static_cast<long long>(reference) - stored + 32767;
	if (distance >= 0 && distance < kPositionPxPeriod) return stored;
	if (distance >= kPositionPxPeriod && distance < 2LL * kPositionPxPeriod) return stored + kPositionPxPeriod;
	if (distance < 0 && distance >= -static_cast<long long>(kPositionPxPeriod)) return stored - kPositionPxPeriod;
	return decodePositionPxFar(stored, distance);
}
// Width and height (declared and laid out) are 32-bit with GEA_CSS_LARGE_BOXES:
// a box can be larger than int16 allows and still fit the screen under a scale
// transform. The bound keeps every size exact in the float math of transform
// projection. Without the family they stay int16, as every screen fits.
#if GEA_CSS_LARGE_BOXES
using layout_extent_t = int32_t;
inline constexpr int kMaxLayoutExtent = 1 << 24;
#else
using layout_extent_t = int16_t;
inline constexpr int kMaxLayoutExtent = 32767;
#endif
inline layout_extent_t clampLayoutExtent(int value)
{
	return static_cast<layout_extent_t>(std::clamp(value, -kMaxLayoutExtent, kMaxLayoutExtent));
}
// Internal value carrier for CSS z-index:auto; numeric stack levels stay int16.
inline constexpr int kZIndexAuto = INT32_MIN;
// Origins keep percentage permille values unchanged; absolute pixel lengths
// occupy a tagged range outside the former int16 representation.
inline constexpr int kAbsoluteOriginTag = 1 << 30;

inline int absoluteOriginPixels(int pixels)
{
	return kAbsoluteOriginTag + std::clamp(pixels, -(1 << 29), (1 << 29) - 1);
}

inline float resolveOriginOffset(int origin, int extent)
{
	return origin >= (1 << 29) ? static_cast<float>(origin - kAbsoluteOriginTag)
	                          : static_cast<float>(extent) * origin * 0.001f;
}

// Dimension expression slots use nonnegative values for pooled expressions,
// -1 for no expression, and these tags for intrinsic sizing keywords.
inline constexpr int kSizeMinContent = -2;
inline constexpr int kSizeMaxContent = -3;
inline constexpr int kSizeFitContent = -4;
// stretch (CSS Sizing 4, 5.1.1): the box fills the space its containing block
// leaves for it. Outside the intrinsic range, so the sites that measure
// intrinsic keywords treat it as an automatic size.
inline constexpr int kSizeStretch = -5;

inline bool isIntrinsicSizeExpression(int value)
{
	return value >= kSizeFitContent && value <= kSizeMinContent;
}
inline constexpr int kScrollDirtyWordCount = (kMaxNodes + 63) / 64;
inline constexpr int kMaxGridTracks = 8;
// Layout-time track capacity: IMPLICIT rows (an auto-flowing grid of N
// children) may far exceed the 8-track template arrays above — a 3-column
// library of 30 books needs 10 rows. Children past the row capacity were
// never positioned and rendered at stale coordinates (stacked on row one).
// Template-declared tracks stay capped at kMaxGridTracks; rows beyond the
// template are implicit (auto-sized), so only the layout locals grow.
inline constexpr int kMaxGridLayoutTracks = 96;
// ComputedStyle::line_height: 0 is normal, so a used line-height of zero (a
// zero length, percentage or number) is stored as kLineHeightZero. The
// 8-bit field cannot hold it and keeps such a value normal.
inline constexpr int kLineHeightZero = GEA_CSS_U8_LINE_HEIGHT ? 0 : -1;
// The line-height a resolved px value stores: zero becomes kLineHeightZero.
inline int storedLineHeight(int px) { return px > 0 ? px : kLineHeightZero; }
// The line advance a stored line-height gives, `normal` for normal.
inline int usedLineHeight(int stored, int normal) { return stored > 0 ? stored : stored < 0 ? 0 : normal; }
inline constexpr int kGridLineSpan = 65536;
// RareStyle::bg_radial_gradient_units flags. With kRadialGradientPxStops the
// from/to stops are absolute distances from the centre in 1/100 px (CSS
// `radial-gradient(circle, red 1px, transparent 1.4px)`), so they do not
// depend on the gradient box; otherwise they are permille of the radius.
// kRadialGradientCircle marks the `circle` shape: equal radii in px.
inline constexpr uint8_t kRadialGradientPxStops = 1;
inline constexpr uint8_t kRadialGradientCircle = 2;

#ifndef GEA_EMBEDDED_RARE_STYLE_SRAM_POOL_ENTRIES
#define GEA_EMBEDDED_RARE_STYLE_SRAM_POOL_ENTRIES 0
#endif
// Compiler-driven hot-field placement: when the app (per geatsc's static knowledge of
// which style fields it uses) reads/writes transform/gradient/etc. every frame, set this
// so the "rare" fields live INLINE in ComputedStyle (a direct load, same cache line —
// spine's access pattern) instead of behind the rstyle() pool indirection (a call + branch
// + a separate cache line per node). For a transform+gradient-heavy app like css-3d-cube,
// the pool indirection is a measured per-node regression on every dirty/dlist/record walk.
#ifndef GEA_EMBEDDED_RARE_STYLE_INLINE
#define GEA_EMBEDDED_RARE_STYLE_INLINE 0
#endif
inline constexpr int8_t kDisplayBlock = 0;
inline constexpr int8_t kDisplayNone = 1;
inline constexpr int8_t kDisplayGrid = 2;
inline constexpr int8_t kDisplayFlex = 3;
// A Display property value carries the box kind in its low bits and extra
// keyword bits above kDisplayFlagShift; the extra bits land in display_explicit.
inline constexpr int kDisplayKindMask = 15;
inline constexpr int kDisplayFlagShift = 4;
inline constexpr int8_t kDisplayExplicit = 1;
inline constexpr int8_t kDisplayFlowRoot = 2; // display: flow-root
// display: inline on a block kind; with kDisplayFlowRoot it is inline-block, and
// on a flex or grid kind inline-flex or inline-grid. Those three are atomic.
inline constexpr int8_t kDisplayInline = 4;
// A table display value carries its part's role above the flag bits
// (RareStyle::table_role). Columns compute to none: they generate no box.
inline constexpr int kTableRoleShift = 8;
inline constexpr uint8_t kTableRoleTable = 1, kTableRoleRowGroup = 2, kTableRoleHeaderGroup = 3, kTableRoleFooterGroup = 4,
                         kTableRoleRow = 5, kTableRoleCell = 6, kTableRoleCaption = 7, kTableRoleColumn = 8, kTableRoleColumnGroup = 9;
inline constexpr int kPositionFixed = 3;
// position: sticky stays in flow; the absolute-coordinate pass shifts it.
inline constexpr int kPositionSticky = 4;
inline bool isOutOfFlowPosition(int position) { return position == 1 || position == kPositionFixed; }
// Existing alignment values occupy the low nibble. Overflow-position is
// independent of the alignment keyword and fits in the existing int8 fields.
inline constexpr int kAlignSafe = 16;
inline constexpr int kAlignUnsafe = 32;
inline constexpr int kAlignStart = 7;
inline constexpr int kAlignEnd = 8;
inline constexpr int kAlignLastBaseline = 9;
inline constexpr int kAlignSelfStart = 10;
inline constexpr int kAlignSelfEnd = 11;
inline constexpr int kAlignLeft = 12;
inline constexpr int kAlignRight = 13;
inline constexpr int kAlignSpaceEvenly = 14;
inline bool isDistributedAlignment(int alignment)
{
	const int keyword = alignment & 15;
	return keyword == 3 || keyword == 4 || keyword == kAlignSpaceEvenly;
}
inline int distributedAlignmentOffset(int alignment, int free, int index, int count)
{
	// Cumulative division keeps rounding error from accumulating across gaps.
	// Distributed alignment falls back to safe start/center on overflow.
	if (free <= 0 || count <= 0) return 0;
	switch (alignment & 15) {
	case 3: return count > 1 ? free * index / (count - 1) : 0;
	case 4: return free * (2 * index + 1) / (2 * count);
	case kAlignSpaceEvenly: return free * (index + 1) / (count + 1);
	default: return 0;
	}
}
inline int usedAlignment(int alignment, int freeSpace, bool reversed = false)
{
	if (alignment < 0) return alignment;
	const int keyword = (alignment & kAlignSafe) && freeSpace < 0 ? kAlignStart : alignment & 15;
	if (keyword == kAlignStart) return reversed ? 2 : 6;
	if (keyword == kAlignEnd) return reversed ? 6 : 2;
	return keyword;
}

enum class NodeType : uint8_t {
	View = 0,
	Text = 1,
	Image = 2,
	Canvas = 3,
	Button = 4,
	VirtualList = 5,
	Camera = 6,
	Audio = 7,
	Comment = 8,
	DocumentFragment = 9
};

inline bool isStructuralNodeType(NodeType type)
{
	return type == NodeType::Comment || type == NodeType::DocumentFragment;
}

inline bool isViewLikeNodeType(NodeType type)
{
	return type == NodeType::View || type == NodeType::Button || type == NodeType::VirtualList;
}

inline bool isNativeButtonNodeType(NodeType type)
{
	return type == NodeType::Button;
}

// Cold/rare style fields. Pooled by default (referenced via ComputedStyle::rare_style),
// or embedded inline in ComputedStyle when GEA_EMBEDDED_RARE_STYLE_INLINE is set (defined
// BEFORE ComputedStyle so it can be a by-value member).
struct RareStyle {
	bool operator==(const RareStyle &) const = default;
#if GEA_UI_SVG
	// SVG paint. Unset (0 / -1) means "inherit from the SVG parent"; the scene
	// resolver walks the svg subtree, so no inheritance machinery runs for them.
	int32_t svg_fill = 0;            // svg::encodePaint
	int32_t svg_stroke = 0;          // svg::encodePaint
	int32_t svg_stroke_width = -1;   // px * 100
	int16_t svg_fill_opacity = -1;   // 0..1000
	int16_t svg_stroke_opacity = -1; // 0..1000
	int8_t svg_stroke_linecap = -1;  // svg::LineCap
	int8_t svg_stroke_linejoin = -1; // svg::LineJoin
	int8_t svg_fill_rule = -1;       // 0 nonzero, 1 evenodd
#else
	static constexpr int32_t svg_fill = 0, svg_stroke = 0, svg_stroke_width = -1;
	static constexpr int16_t svg_fill_opacity = -1, svg_stroke_opacity = -1;
	static constexpr int8_t svg_stroke_linecap = -1, svg_stroke_linejoin = -1, svg_fill_rule = -1;
#endif
	// Logical edges: block-start/end, inline-start/end.
#if GEA_CSS_MARGIN_TRIM
	uint8_t margin_trim = 0;
#else
	static constexpr uint8_t margin_trim = 0;
#endif
	// Multi-column: column-count (0 = auto). Sits in padding.
	uint8_t column_count = 0;
	// CSS atom of a custom block-ellipsis string; 0 = the default ellipsis.
	// Only used when line_clamp_flags has block-ellipsis set. Sits in padding.
	uint16_t block_ellipsis = 0;
	// IEEE float bits travel through the existing integer style-value transport.
	// Negative ratios mean `auto <ratio>` (prefer a replaced element's natural ratio).
#if GEA_CSS_ASPECT_RATIO
	int32_t aspect_ratio = 0;
#else
	static constexpr int32_t aspect_ratio = 0;
#endif
#if GEA_CSS_FLEX_LINE_COUNT
	int32_t flex_line_count = 1;
#else
	static constexpr int32_t flex_line_count = 1;
#endif
#if GEA_CSS_FLEX_BASIS_EXPRESSIONS
	int32_t flex_basis_expression = -1;
#else
	static constexpr int32_t flex_basis_expression = -1;
#endif
#if GEA_CSS_LINE_HEIGHT_EXPRESSIONS
	int32_t line_height_expression = -1;
#else
	static constexpr int32_t line_height_expression = -1;
#endif
	// Individual grid item alignment; auto defers to the parent's justify-items.
#if GEA_CSS_JUSTIFY_SELF
	int8_t justify_self = -1;
#else
	static constexpr int8_t justify_self = -1;
#endif
	// Computed contain flags: size, inline-size, layout, style, paint.
	// Consumed by document background propagation and block size containment.
#if GEA_CSS_CONTAINMENT
	uint8_t containment = 0;
#else
	static constexpr uint8_t containment = 0;
#endif
#if GEA_CSS_BACKGROUND_LAYERS
	uint16_t bg_clip = 0; // Interned clip list; zero is border-box.
#else
	static constexpr uint16_t bg_clip = 0; // Interned clip list; zero is border-box.
#endif
	// row-start, column-start, row-end, column-end; zero is auto. Positive
	// spans carry kGridLineSpan, while signed integers retain explicit lines.
#if GEA_CSS_GRID
	int32_t grid_line[4] = {};
#else
	static constexpr int32_t grid_line[4] = {};
#endif
	// Deferred box edges; absent expressions do not allocate a rare-style record.
#if GEA_CSS_BOX_EXPRESSIONS
	int32_t margin_expression[4] = {-1, -1, -1, -1};
#else
	static constexpr int32_t margin_expression[4] = {-1, -1, -1, -1};
#endif
#if GEA_CSS_BOX_EXPRESSIONS
	int32_t padding_expression[4] = {-1, -1, -1, -1};
#else
	static constexpr int32_t padding_expression[4] = {-1, -1, -1, -1};
#endif
	// --- grid (display:grid track templates) ---
#if GEA_CSS_GRID
	int8_t grid_column_count = 0;
	int8_t grid_row_count = 0;
	int8_t grid_column_type[kMaxGridTracks] = {};
	int8_t grid_row_type[kMaxGridTracks] = {};
	int16_t grid_column_value[kMaxGridTracks] = {};
	int16_t grid_row_value[kMaxGridTracks] = {};
	// A repeat(auto-fill | auto-fit, ...) in the template (0: none): bit 7
	// set, bit 6 auto-fit, bits 3-5 its first track, bits 0-2 its track count
	// less one. Grid layout repeats those tracks to fill the container.
	uint8_t grid_column_repeat = 0;
	uint8_t grid_row_repeat = 0;

#else
	static constexpr int8_t grid_column_count = 0;
	static constexpr int8_t grid_row_count = 0;
	static constexpr int8_t grid_column_type[kMaxGridTracks] = {};
	static constexpr int8_t grid_row_type[kMaxGridTracks] = {};
	static constexpr int16_t grid_column_value[kMaxGridTracks] = {};
	static constexpr int16_t grid_row_value[kMaxGridTracks] = {};
	static constexpr uint8_t grid_column_repeat = 0;
	static constexpr uint8_t grid_row_repeat = 0;

#endif

	// --- transform / perspective (defaults must match NodeLifecycle::init:
	//     scale 1000 = 1.0x, origins 500 = 50% center; the rest 0) ---
	// Authored identity effects still establish positioning containing blocks.
#if GEA_CSS_TRANSFORMS
	uint8_t transform_present = 0;
	uint8_t transform_preserve_3d = 0;
	uint8_t rotate_present = 0;
	int16_t rotate_angle = 0;
	int32_t rotate_axis_x = 0, rotate_axis_y = 0, rotate_axis_z = 1000000;
	int16_t scale_x = 1000, scale_y = 1000, scale_z = 1000;
	uint8_t scale_present = 0;
	uint8_t translate_present = 0;
	uint8_t transform_translate_outer_axes = 0;
	int16_t translate_x = 0, translate_y = 0, translate_z = 0;
	int16_t translate_x_percent = 0, translate_y_percent = 0;
	int16_t transform_rotate = 0;
	int16_t transform_rotate_x = 0;
	int16_t transform_rotate_y = 0;
	int16_t transform_translate_x = 0;
	int16_t transform_translate_y = 0;
	int16_t transform_translate_z = 0;
	int16_t transform_translate_x_percent = 0;
	int16_t transform_translate_y_percent = 0;
	int16_t transform_scale_x = 1000;
	int16_t transform_scale_y = 1000;
	int16_t transform_scale_z = 1000;
	int32_t transform_origin_x = 500;
	int32_t transform_origin_y = 500;
	int16_t perspective = 0;
	int32_t perspective_origin_x = 500;
	int32_t perspective_origin_y = 500;

#else
	static constexpr uint8_t transform_present = 0;
	static constexpr uint8_t transform_preserve_3d = 0;
	static constexpr uint8_t rotate_present = 0;
	static constexpr int16_t rotate_angle = 0;
	static constexpr int32_t rotate_axis_x = 0, rotate_axis_y = 0, rotate_axis_z = 1000000;
	static constexpr int16_t scale_x = 1000, scale_y = 1000, scale_z = 1000;
	static constexpr uint8_t scale_present = 0;
	static constexpr uint8_t translate_present = 0;
	static constexpr uint8_t transform_translate_outer_axes = 0;
	static constexpr int16_t translate_x = 0, translate_y = 0, translate_z = 0;
	static constexpr int16_t translate_x_percent = 0, translate_y_percent = 0;
	static constexpr int16_t transform_rotate = 0;
	static constexpr int16_t transform_rotate_x = 0;
	static constexpr int16_t transform_rotate_y = 0;
	static constexpr int16_t transform_translate_x = 0;
	static constexpr int16_t transform_translate_y = 0;
	static constexpr int16_t transform_translate_z = 0;
	static constexpr int16_t transform_translate_x_percent = 0;
	static constexpr int16_t transform_translate_y_percent = 0;
	static constexpr int16_t transform_scale_x = 1000;
	static constexpr int16_t transform_scale_y = 1000;
	static constexpr int16_t transform_scale_z = 1000;
	static constexpr int32_t transform_origin_x = 500;
	static constexpr int32_t transform_origin_y = 500;
	static constexpr int16_t perspective = 0;
	static constexpr int32_t perspective_origin_x = 500;
	static constexpr int32_t perspective_origin_y = 500;
#endif
#if GEA_CSS_FILTERS
	uint8_t filter_present = 0;
#else
	static constexpr uint8_t filter_present = 0;
#endif

	// --- filter / box-shadow (all default 0 = no effect) ---
#if GEA_CSS_FILTERS
	int16_t filter_blur_radius = 0;
#else
	static constexpr int16_t filter_blur_radius = 0;
#endif
#if GEA_CSS_BOX_SHADOW
	uint8_t box_shadow_inset = 0;
#else
	static constexpr uint8_t box_shadow_inset = 0;
#endif
#if GEA_CSS_BOX_SHADOW
	int16_t box_shadow_offset_x = 0;
#else
	static constexpr int16_t box_shadow_offset_x = 0;
#endif
#if GEA_CSS_BOX_SHADOW
	int16_t box_shadow_offset_y = 0;
#else
	static constexpr int16_t box_shadow_offset_y = 0;
#endif
#if GEA_CSS_BOX_SHADOW
	int16_t box_shadow_blur_radius = 0;
#else
	static constexpr int16_t box_shadow_blur_radius = 0;
#endif
#if GEA_CSS_BOX_SHADOW
	int16_t box_shadow_spread = 0;
#else
	static constexpr int16_t box_shadow_spread = 0;
#endif
#if GEA_CSS_BOX_SHADOW
	style_color_t box_shadow_color = 0;
#else
	static constexpr style_color_t box_shadow_color = 0;
#endif
#if GEA_CSS_BOX_SHADOW
	uint8_t box_shadow_alpha = 0;
#else
	static constexpr uint8_t box_shadow_alpha = 0;
#endif

	// --- per-side borders (default white/opaque, matching NodeLifecycle::init;
	//     only relevant when a side width > 0, which is rare) ---
#if GEA_CSS_SIDE_BORDERS
	int16_t border_side_width[4] = {};
#else
	static constexpr int16_t border_side_width[4] = {};
#endif
	// Per-side CSS border-style: 0 solid; 1 groove; 2 ridge; 3 inset; 4 outset;
	// 5 dashed; 6 dotted (kBorderStyleDashed/kBorderStyleDotted). Only 1-4 are
	// shaded relief; dashed/dotted are stroked by renderers that support them.
#if GEA_CSS_BORDER_RELIEF
	uint8_t border_relief[4] = {};
#else
	static constexpr uint8_t border_relief[4] = {};
#endif
#if GEA_CSS_SIDE_BORDERS
	style_color_t border_side_color[4] = {
		gea::framework::graphics::pixel::nativeColor(255, 255, 255),
		gea::framework::graphics::pixel::nativeColor(255, 255, 255),
		gea::framework::graphics::pixel::nativeColor(255, 255, 255),
		gea::framework::graphics::pixel::nativeColor(255, 255, 255),
	};

	uint8_t border_side_alpha[4] = {255, 255, 255, 255};
#else
	static constexpr style_color_t border_side_color[4] = {
		gea::framework::graphics::pixel::nativeColor(255, 255, 255),
		gea::framework::graphics::pixel::nativeColor(255, 255, 255),
		gea::framework::graphics::pixel::nativeColor(255, 255, 255),
		gea::framework::graphics::pixel::nativeColor(255, 255, 255),
	};

	static constexpr uint8_t border_side_alpha[4] = {255, 255, 255, 255};
#endif

	// --- linear / overlay / radial gradients + background grid (defaults match
	//     NodeLifecycle::init: alphas 255, stops 500/1000, angle 1800, radial
	//     center/extent 500/1000) ---
#if GEA_CSS_BACKGROUND_LAYERS
	uint16_t bg_image_layer_count = 1; // Includes none layers.
	// Multi-column: column-width in px, -1 = auto. Sits in padding.
	int16_t column_width = -1;
	// bg_blend and the five border-image handles sit between the layer count
	// and the int32 lists; without them RareStyle is four bytes smaller.
#if GEA_CSS_BACKGROUND_BLEND
	uint8_t bg_blend = 0; // Interned background-blend-mode list; zero is all normal.
#endif
#if GEA_CSS_BORDER_IMAGE
	// border-image-* (see StyleValues::borderImageSource/Sides/Repeat): interned
	// handles, zero is the initial value.
	uint8_t border_image_source = 0;
	uint8_t border_image_slice = 0;
	uint8_t border_image_width = 0;
	uint8_t border_image_outset = 0;
	uint8_t border_image_repeat = 0; // bits 0-1 horizontal, 2-3 vertical: stretch, repeat, round, space
#endif
	int32_t bg_size_list = -1, bg_position_list = -1, bg_repeat_list = -1;
	int32_t bg_attachment_list = -1, bg_origin_list = -1;
#if GEA_CSS_BACKGROUND_IMAGES
	// Interned list of the url() layers, each layer index with its image
	// (StyleValues::backgroundImageLayers). -1: none.
	int32_t bg_image_list = -1;
#endif
#else
	static constexpr uint16_t bg_image_layer_count = 1; // Includes none layers.
	// Multi-column: column-width in px, -1 = auto. Stored unconditionally like
	// column_count; with background layers it sits in their padding above.
	int16_t column_width = -1;
	static constexpr int32_t bg_size_list = -1, bg_position_list = -1, bg_repeat_list = -1;
	static constexpr int32_t bg_attachment_list = -1, bg_origin_list = -1;
#if GEA_CSS_BACKGROUND_BLEND
	uint8_t bg_blend = 0;
#endif
#if GEA_CSS_BORDER_IMAGE
	uint8_t border_image_source = 0;
	uint8_t border_image_slice = 0;
	uint8_t border_image_width = 0;
	uint8_t border_image_outset = 0;
	uint8_t border_image_repeat = 0;
#endif
#endif
#if !GEA_CSS_BACKGROUND_BLEND
	static constexpr uint8_t bg_blend = 0;
#endif
#if !GEA_CSS_BACKGROUND_IMAGES
	static constexpr int32_t bg_image_list = -1;
#endif
#if !GEA_CSS_BORDER_IMAGE
	static constexpr uint8_t border_image_source = 0;
	static constexpr uint8_t border_image_slice = 0;
	static constexpr uint8_t border_image_width = 0;
	static constexpr uint8_t border_image_outset = 0;
	static constexpr uint8_t border_image_repeat = 0;
#endif
#if GEA_EMBEDDED_RENDERER_LINEAR_GRADIENTS || GEA_EMBEDDED_RENDERER_RADIAL_GRADIENTS
	uint16_t bg_gradient_layer = 0, bg_overlay_gradient_layer = 0, bg_radial_gradient_layer = 0;
	style_color_t bg_gradient_from_color = 0;
	style_color_t bg_gradient_mid_color = 0;
	style_color_t bg_gradient_to_color = 0;
	uint8_t bg_gradient_from_alpha = 255;
	uint8_t bg_gradient_mid_alpha = 255;
	uint8_t bg_gradient_to_alpha = 255;
	uint16_t bg_gradient_mid_stop = 500;
	uint16_t bg_gradient_to_stop = 1000;
	uint8_t bg_gradient_has_mid = 0;
	int16_t bg_gradient_angle = 1800;
	uint8_t bg_gradient_space = 0;  // gradient_space::pack, 0 for sRGB
	uint8_t bg_overlay_gradient = 0;
	style_color_t bg_overlay_gradient_from_color = 0;
	style_color_t bg_overlay_gradient_mid_color = 0;
	style_color_t bg_overlay_gradient_to_color = 0;
	uint8_t bg_overlay_gradient_from_alpha = 255;
	uint8_t bg_overlay_gradient_mid_alpha = 255;
	uint8_t bg_overlay_gradient_to_alpha = 255;
	uint16_t bg_overlay_gradient_mid_stop = 500;
	uint16_t bg_overlay_gradient_to_stop = 1000;
	uint8_t bg_overlay_gradient_has_mid = 0;
	int16_t bg_overlay_gradient_angle = 1800;
	uint8_t bg_overlay_gradient_space = 0;
	uint8_t bg_radial_gradient = 0;
	style_color_t bg_radial_gradient_from_color = 0;
	style_color_t bg_radial_gradient_to_color = 0;
	uint8_t bg_radial_gradient_from_alpha = 255;
	uint8_t bg_radial_gradient_to_alpha = 255;
	uint16_t bg_radial_gradient_stop = 1000;
	// Where the from colour ends: permille of the radius, or centi-px when
	// bg_radial_gradient_units has kRadialGradientPxStops (then
	// bg_radial_gradient_stop is centi-px too). See kRadialGradient* below.
	uint16_t bg_radial_gradient_from_stop = 0;
	uint8_t bg_radial_gradient_units = 0;
	int16_t bg_radial_gradient_cx = 500;
	int16_t bg_radial_gradient_cy = 500;
	int16_t bg_radial_gradient_rx = 1000;
	int16_t bg_radial_gradient_ry = 1000;
	uint8_t bg_grid_axes = 0;
	style_color_t bg_grid_color = 0;
	uint8_t bg_grid_alpha = 255;
	uint16_t bg_grid_step_x = 0;
	uint16_t bg_grid_step_y = 0;
	uint8_t bg_grid_line_x = 0;
		uint8_t bg_grid_line_y = 0;
#else
	static constexpr uint16_t bg_gradient_layer = 0, bg_overlay_gradient_layer = 0, bg_radial_gradient_layer = 0;
	static constexpr style_color_t bg_gradient_from_color = 0;
	static constexpr style_color_t bg_gradient_mid_color = 0;
	static constexpr style_color_t bg_gradient_to_color = 0;
	static constexpr uint8_t bg_gradient_from_alpha = 255;
	static constexpr uint8_t bg_gradient_mid_alpha = 255;
	static constexpr uint8_t bg_gradient_to_alpha = 255;
	static constexpr uint16_t bg_gradient_mid_stop = 500;
	static constexpr uint16_t bg_gradient_to_stop = 1000;
	static constexpr uint8_t bg_gradient_has_mid = 0;
	static constexpr int16_t bg_gradient_angle = 1800;
	static constexpr uint8_t bg_gradient_space = 0;
	static constexpr uint8_t bg_overlay_gradient = 0;
	static constexpr style_color_t bg_overlay_gradient_from_color = 0;
	static constexpr style_color_t bg_overlay_gradient_mid_color = 0;
	static constexpr style_color_t bg_overlay_gradient_to_color = 0;
	static constexpr uint8_t bg_overlay_gradient_from_alpha = 255;
	static constexpr uint8_t bg_overlay_gradient_mid_alpha = 255;
	static constexpr uint8_t bg_overlay_gradient_to_alpha = 255;
	static constexpr uint16_t bg_overlay_gradient_mid_stop = 500;
	static constexpr uint16_t bg_overlay_gradient_to_stop = 1000;
	static constexpr uint8_t bg_overlay_gradient_has_mid = 0;
	static constexpr int16_t bg_overlay_gradient_angle = 1800;
	static constexpr uint8_t bg_overlay_gradient_space = 0;
	static constexpr uint8_t bg_radial_gradient = 0;
	static constexpr style_color_t bg_radial_gradient_from_color = 0;
	static constexpr style_color_t bg_radial_gradient_to_color = 0;
	static constexpr uint8_t bg_radial_gradient_from_alpha = 255;
	static constexpr uint8_t bg_radial_gradient_to_alpha = 255;
	static constexpr uint16_t bg_radial_gradient_stop = 1000;
	static constexpr uint16_t bg_radial_gradient_from_stop = 0;
	static constexpr uint8_t bg_radial_gradient_units = 0;
	static constexpr int16_t bg_radial_gradient_cx = 500;
	static constexpr int16_t bg_radial_gradient_cy = 500;
	static constexpr int16_t bg_radial_gradient_rx = 1000;
	static constexpr int16_t bg_radial_gradient_ry = 1000;
	static constexpr uint8_t bg_grid_axes = 0;
	static constexpr style_color_t bg_grid_color = 0;
	static constexpr uint8_t bg_grid_alpha = 255;
	static constexpr uint16_t bg_grid_step_x = 0;
	static constexpr uint16_t bg_grid_step_y = 0;
	static constexpr uint8_t bg_grid_line_x = 0;
	static constexpr uint8_t bg_grid_line_y = 0;
#endif
	// CSS Overflow 4 line clamping: max-lines (0 = none, capped at 255) and
	// flags: 1 = continue: collapse or discard, 2 = block-ellipsis other than
	// none, 4 / 8 = column-count / column-width set (a multicol container never
	// clamps), 16 = column-fill: auto, 32 = continue: discard, 64 = column-span:
	// all. Both sit in trailing padding, so RareStyle keeps its size.
#if GEA_CSS_LINE_CLAMP
	uint8_t max_lines = 0;
#else
	static constexpr uint8_t max_lines = 0;
#endif
#if GEA_CSS_LINE_CLAMP || GEA_CSS_MULTICOL
	uint8_t line_clamp_flags = 0;
#else
	static constexpr uint8_t line_clamp_flags = 0;
#endif
	// Forced column breaks: 1 = break-before, 2 = break-after (column or
	// always; CSS Fragmentation 3.1).
#if GEA_CSS_MULTICOL
	uint8_t break_flags = 0;
#else
	static constexpr uint8_t break_flags = 0;
#endif
	// A table part's kTableRole* (ComputedStyle::table_part says it has one),
	// border-collapse: collapse, and border-spacing in px.
#if GEA_CSS_TABLES
	uint8_t table_role = 0;
	uint8_t border_collapse = 0;
	int16_t border_spacing_x = 0, border_spacing_y = 0;
#else
	static constexpr uint8_t table_role = 0;
	static constexpr uint8_t border_collapse = 0;
	static constexpr int16_t border_spacing_x = 0, border_spacing_y = 0;
#endif
	};

// Individual translation is applied outside the transform list. Its translation
// therefore adds to the list translation, while authored values stay independent.
inline bool hasIndividualLinearTransform(const RareStyle &s)
{
	return ((s.rotate_angle % 3600) != 0 && (s.rotate_axis_x || s.rotate_axis_y || s.rotate_axis_z)) ||
	       s.scale_x != 1000 || s.scale_y != 1000 || s.scale_z != 1000;
}
inline int composedTranslateX(const RareStyle &s) { return int(s.transform_translate_x) + s.translate_x; }
inline int composedTranslateY(const RareStyle &s) { return int(s.transform_translate_y) + s.translate_y; }
inline int composedTranslateZ(const RareStyle &s) { return int(s.transform_translate_z) + s.translate_z; }
inline int composedTranslateXPercent(const RareStyle &s) { return int(s.transform_translate_x_percent) + s.translate_x_percent; }
inline int composedTranslateYPercent(const RareStyle &s) { return int(s.transform_translate_y_percent) + s.translate_y_percent; }

#define GEA_CSS_RARE_STYLE (GEA_CSS_ASPECT_RATIO || GEA_CSS_BACKGROUND_BLEND || GEA_CSS_BACKGROUND_LAYERS || GEA_CSS_BORDER_IMAGE || GEA_CSS_BORDER_RELIEF || GEA_CSS_BOX_EXPRESSIONS || GEA_CSS_BOX_SHADOW || GEA_CSS_CONTAINMENT || GEA_CSS_FILTERS || GEA_CSS_FLEX_BASIS_EXPRESSIONS || GEA_CSS_FLEX_LINE_COUNT || GEA_CSS_GRID || GEA_CSS_JUSTIFY_SELF || GEA_CSS_LINE_CLAMP || GEA_CSS_LINE_HEIGHT_EXPRESSIONS || GEA_CSS_MARGIN_TRIM || GEA_CSS_MULTICOL || GEA_CSS_SIDE_BORDERS || GEA_CSS_TABLES || GEA_CSS_TRANSFORMS || GEA_EMBEDDED_RENDERER_LINEAR_GRADIENTS || GEA_EMBEDDED_RENDERER_RADIAL_GRADIENTS || GEA_UI_SVG)
static_assert(GEA_CSS_RARE_STYLE || std::is_empty<RareStyle>::value, "An unguarded rare field requires a reachability family");

struct ComputedStyle {
	bool operator==(const ComputedStyle &) const = default;
	uint8_t display : 2;
	// True iff the `display` property was explicitly authored (a CSS rule or
	// inline style set it), as opposed to the kDisplayBlock default. Lets the
	// inline-formatting heuristic distinguish an explicit `display:block` on an
	// inline-level tag (e.g. <span style="display:block">, which is block-level
	// and stacks) from a span's default inline behaviour. Mirrors
	// flex_direction_explicit. Other bits: kDisplayFlowRoot, kDisplayInline.
#if GEA_CSS_DISPLAY_EXPLICIT
	uint8_t display_explicit : 3;
#else
	static constexpr uint8_t display_explicit = 0;
#endif
	// A table part (display: table and its parts): its role is
	// rstyle().table_role. Shares the display byte.
#if GEA_CSS_TABLES
	uint8_t table_part : 1;
#else
	static constexpr uint8_t table_part = 0;
#endif
#if GEA_CSS_TEXT_ALIGN
	int8_t text_align;  // 0 start, 1 center, 2 right, 3 left, 4 end
#else
	static constexpr int8_t text_align = 0;
#endif
	int8_t overflow : 3;
	uint8_t position : 3;  // kPositionSticky needs the third bit
	uint8_t has_bg : 1;
#if GEA_CSS_Z_INDEX
	uint8_t z_index_auto : 1;
#else
	static constexpr int8_t z_index_auto = 1;
#endif
// A proven single byte radius fills the leading text-alignment slot when
// that field is absent. Its read remains one ordinary byte load.
#if GEA_CSS_U8_RADIUS && GEA_CSS_RADIUS_COUNT == 1 && !GEA_CSS_TEXT_ALIGN
	uint8_t border_radius[1];
#endif
#if GEA_CSS_FLEX_DIRECTION
	int8_t flex_direction;
#else
	static constexpr int8_t flex_direction = 0;
#endif
#if GEA_CSS_FLEX_DIRECTION
	int8_t flex_direction_explicit;
#else
	static constexpr int8_t flex_direction_explicit = 0;
#endif
#if GEA_CSS_FLEX_WRAP
	int8_t flex_wrap;
#else
	static constexpr int8_t flex_wrap = 0;
#endif // low bits: 0 nowrap, 1 wrap, 2 wrap-reverse; bit 2: balance
#if GEA_CSS_JUSTIFY_CONTENT
	int8_t justify_content;
#else
	static constexpr int8_t justify_content = 0;
#endif
#if GEA_CSS_ALIGN_ITEMS
	int8_t align_items;
#else
	static constexpr int8_t align_items = 0;
#endif
#if GEA_CSS_JUSTIFY_ITEMS
	int8_t justify_items;
#else
	static constexpr int8_t justify_items = 0;
#endif
#if GEA_CSS_ALIGN_CONTENT
	int8_t align_content;
#else
	static constexpr int8_t align_content = 0;
#endif
#if GEA_CSS_ALIGN_SELF
	int8_t align_self;
#else
	static constexpr int8_t align_self = -1;
#endif
#if GEA_CSS_GAP && !GEA_CSS_U8_GAP
	int16_t gap;
#endif
	// text-emphasis-color when text_emphasis says it is explicit. Inherited;
	// sits in padding on 16-bit colour builds.
#if GEA_CSS_TEXT_EMPHASIS
	style_color_t text_emphasis_color;
#else
	static constexpr style_color_t text_emphasis_color = 0;
#endif
	// -webkit-text-fill-color (inherited): text_fill_set 0 is currentColor,
	// 1 fills glyphs with text_fill_color at text_fill_alpha.
#if GEA_CSS_TEXT_FILL_COLOR
	style_color_t text_fill_color;
	uint8_t text_fill_alpha;
	uint8_t text_fill_set;
#else
	static constexpr style_color_t text_fill_color = 0;
	static constexpr uint8_t text_fill_alpha = 255;
	static constexpr uint8_t text_fill_set = 0;
#endif
#if GEA_CSS_BOX_SIZING
	int8_t box_sizing; // 0: content-box (CSS initial), 1: border-box
#else
	static constexpr int8_t box_sizing = 0;
#endif
#if GEA_CSS_FLOATS
	int8_t float_side;
#else
	static constexpr int8_t float_side = 0;
#endif // 0: none, 1: left, 2: right
#if GEA_CSS_FLOATS
	int8_t clear_side;
#else
	static constexpr int8_t clear_side = 0;
#endif // 0: none, 1: left, 2: right, 3: both
#if GEA_CSS_WRITING_MODE
	int8_t writing_mode;
#else
	static constexpr int8_t writing_mode = 0;
#endif // -1: inherit, 0: horizontal-tb, 1: vertical-lr, 2: vertical-rl, 3: sideways-rl, 4: sideways-lr
#if GEA_CSS_WRITING_MODE
	int8_t direction;
#else
	static constexpr int8_t direction = 0;
#endif // -1: inherit, 0: ltr, 1: rtl
#if GEA_CSS_MARGIN_AUTO
	uint8_t margin_auto; // TRBL bit mask; numeric margins remain zero for auto
#else
	static constexpr uint8_t margin_auto = 0;
#endif
#if GEA_CSS_AXIS_GAP
	int16_t row_gap, column_gap; // kUnset falls back to native gap
#else
	static constexpr int16_t row_gap = kUnset, column_gap = kUnset;
#endif
#if GEA_CSS_PERCENT_GAP
	int16_t row_gap_percent, column_gap_percent;
#else
	static constexpr int16_t row_gap_percent = kUnset, column_gap_percent = kUnset;
#endif
	// Fits the alignment gap before the 32-bit fields. A literal common border
	// color must not allocate a rare-style record merely for its binding flags.
	// Bits 0..3: explicit side colors; bit 4: literal common color;
	// bits 5..8: explicit side currentColor. Unspecified colors use currentColor.
#if GEA_CSS_BORDER_COLORS && !GEA_CSS_U8_BORDER_FLAGS
	uint16_t border_color_flags = 0;
#endif
#if GEA_CSS_ORDER
	int32_t order; // Stable ordering of flex/grid items; never changes tree order.
#else
	static constexpr int32_t order = 0;
#endif
	// Inherited unitless line-height number as IEEE float bits; -1 means length/normal.
	// Keep this common inherited value out of the much larger rare-style allocation.
#if GEA_CSS_LINE_HEIGHT_MULTIPLIER
	int32_t line_height_multiplier;
#else
	static constexpr int32_t line_height_multiplier = -1;
#endif

#if GEA_CSS_WIDTH_EXPRESSIONS
	int32_t width_expression;
#else
	static constexpr int32_t width_expression = -1;
#endif
#if GEA_CSS_HEIGHT_EXPRESSIONS
	int32_t height_expression;
#else
	static constexpr int32_t height_expression = -1;
#endif
	layout_extent_t width, height; // kUnset: auto; see kMaxLayoutExtent
#if GEA_CSS_WIDTH_PERCENT
	int16_t width_percent;
#else
	static constexpr int16_t width_percent = kUnset;
#endif
#if GEA_CSS_HEIGHT_PERCENT
	int16_t height_percent;
#else
	static constexpr int16_t height_percent = kUnset;
#endif
#if GEA_CSS_MIN_WIDTH
	int16_t min_width;
#else
	static constexpr int16_t min_width = kUnset;
#endif
#if GEA_CSS_MIN_HEIGHT
	int16_t min_height;
#else
	static constexpr int16_t min_height = kUnset;
#endif
#if GEA_CSS_MAX_WIDTH
	int16_t max_width;
#else
	static constexpr int16_t max_width = kUnset;
#endif
#if GEA_CSS_MAX_HEIGHT
	int16_t max_height;
#else
	static constexpr int16_t max_height = kUnset;
#endif
#if GEA_CSS_FLEX_FACTORS && !GEA_CSS_U8_FLEX
	int16_t flex;
	int16_t flex_shrink;
#endif
	// CSS `flex-basis` as a definite main-axis length in px, or kUnset for `auto`
	// (the default — main size comes from content / flex-grow). When definite, the
	// flex item's main-axis size is set to this basis before grow/shrink, so
	// `flex: 0 0 26px` yields a 26px item instead of stretching to fill or sizing
	// to content. Percentage and `auto` bases resolve to kUnset (content-sized).
#if GEA_CSS_FLEX_BASIS
	int16_t flex_basis;
#else
	static constexpr int16_t flex_basis = kUnset;
#endif

#if GEA_CSS_PADDING && !GEA_CSS_U8_PADDING
	int16_t padding[4];
#endif
#if GEA_CSS_MARGINS
	int16_t margin[4];
#else
	static constexpr int16_t margin[4] = {};
#endif

	// Pixel offsets stay int16 (they are on every node). A <virtual-list> row's
	// top passes 32767 px deep in a long list, so setters store offsets with
	// encodePositionPx and readers of a list's slots unwrap them next to the
	// list's scroll position (decodePositionPxNear).
#if GEA_CSS_POSITION_PX_ALL
	int16_t pos_offsets[4];
#else
#if GEA_CSS_POSITION_TOP
	int16_t pos_top;
#else
	static constexpr int16_t pos_top = kUnset;
#endif
#if GEA_CSS_POSITION_RIGHT
	int16_t pos_right;
#else
	static constexpr int16_t pos_right = kUnset;
#endif
#if GEA_CSS_POSITION_BOTTOM
	int16_t pos_bottom;
#else
	static constexpr int16_t pos_bottom = kUnset;
#endif
#if GEA_CSS_POSITION_LEFT
	int16_t pos_left;
#else
	static constexpr int16_t pos_left = kUnset;
#endif
#endif
#if GEA_CSS_POSITION_PERCENT_ALL
	int16_t pos_offset_percent[4];
#else
#if GEA_CSS_POSITION_TOP_PERCENT
	int16_t pos_percent_top;
#else
	static constexpr int16_t pos_percent_top = kUnset;
#endif
#if GEA_CSS_POSITION_RIGHT_PERCENT
	int16_t pos_percent_right;
#else
	static constexpr int16_t pos_percent_right = kUnset;
#endif
#if GEA_CSS_POSITION_BOTTOM_PERCENT
	int16_t pos_percent_bottom;
#else
	static constexpr int16_t pos_percent_bottom = kUnset;
#endif
#if GEA_CSS_POSITION_LEFT_PERCENT
	int16_t pos_percent_left;
#else
	static constexpr int16_t pos_percent_left = kUnset;
#endif
#endif
#if GEA_CSS_Z_INDEX
	int16_t z_index;
#else
	static constexpr int16_t z_index = 0;
#endif

	// Group byte-sized paint flags before native colours. Keep natural alignment
	// without paying padding between each RGB565 colour and its flags.
	uint8_t bg_alpha;
#if GEA_EMBEDDED_RENDERER_LINEAR_GRADIENTS
	int8_t bg_fill;
#else
	static constexpr int8_t bg_fill = 0;
#endif
#if GEA_CSS_ACTIVE_BACKGROUND
	int8_t has_active_bg;
#else
	static constexpr int8_t has_active_bg = 0;
#endif
#if GEA_CSS_TEXT_ALPHA
	uint8_t text_alpha;
#else
	static constexpr uint8_t text_alpha = 255;
#endif
#if GEA_CSS_BORDER_ALPHA
	uint8_t border_alpha;
#else
	static constexpr uint8_t border_alpha = 255;
#endif
#if GEA_CSS_LINE_HEIGHT && GEA_CSS_U8_LINE_HEIGHT
	uint8_t line_height;
#endif
	style_color_t bg_color;
	// text-emphasis (inherited): bits 0-2 mark 0 none, 1 dot, 2 circle,
	// 3 double-circle, 4 triangle, 5 sesame; bit 3 open; bit 4 under; bits 5-6
	// colour 0 currentColor, 1 text_emphasis_color, 2 transparent. In padding.
#if GEA_CSS_TEXT_EMPHASIS
	uint8_t text_emphasis;
#else
	static constexpr uint8_t text_emphasis = 0;
#endif
	// linear/overlay/radial gradients + background-grid moved to RareStyle (rare).
#if GEA_CSS_ACTIVE_BACKGROUND
	style_color_t active_bg_color;
#else
	static constexpr style_color_t active_bg_color = 0;
#endif
	// CSS `vertical-align` of an inline-level box: 0 baseline, 1 top, 2 bottom,
	// 3 middle, 4 text-top, 5 text-bottom, 6 sub, 7 super. Sits in padding.
	int8_t vertical_align;
	style_color_t text_color;
#if GEA_CSS_OPACITY
	uint8_t opacity;
#else
	static constexpr uint8_t opacity = 255;
#endif
#if GEA_CSS_BLINK
	int16_t blink_interval_ms;
	int32_t blink_started_ms;
	uint8_t blink_visible;
#else
	static constexpr int16_t blink_interval_ms = 0;
	static constexpr int32_t blink_started_ms = 0;
	static constexpr uint8_t blink_visible = 1;
#endif
	// CSS `text-align-last`: 0 = auto (follow text-align), otherwise a text_align
	// value plus one. Inherited. Sits in padding, so ComputedStyle keeps its size.
	int8_t text_align_last;
	// CSS `text-wrap-style`: 0 = auto, 1 = balance. Inherited.
	int8_t text_wrap_style;

#if GEA_CSS_BORDER_WIDTHS && !GEA_CSS_U8_BORDER
	int16_t border_width;
#endif
#if GEA_CSS_BORDER_COLORS
	style_color_t border_color;
#else
	static constexpr style_color_t border_color = gea::framework::graphics::pixel::nativeColor(255, 255, 255);
#endif
	// per-side border width/color/alpha moved to RareStyle (rare); border_radius
	// stays here (rounded rects are common).
#if !GEA_CSS_U8_RADIUS
	int16_t border_radius[GEA_CSS_RADIUS_COUNT];
#endif
#if GEA_CSS_PERCENT_RADIUS
	int16_t border_radius_percent[GEA_CSS_RADIUS_COUNT];
#else
	static constexpr int16_t border_radius_percent[4] = {kUnset, kUnset, kUnset, kUnset};
#endif

	// transform / perspective / filter / box-shadow moved to RareStyle (rare).

#if GEA_CSS_FONT_STRETCH
	// Percentage in tenths: 1000 = normal 100%, preserving 87.5%.
	int16_t font_stretch;
#else
	static constexpr int16_t font_stretch = 1000;
#endif
	int16_t font_id;
#if !GEA_CSS_U8_FONT
	int16_t font_size;
#endif
#if GEA_CSS_FONT_WEIGHT
	int16_t font_weight;
#else
	static constexpr int16_t font_weight = 400;
#endif
#if !GEA_CSS_LINE_HEIGHT
	static constexpr int16_t line_height = 0;
#elif !GEA_CSS_U8_LINE_HEIGHT
	int16_t line_height;
#endif

#if GEA_CSS_OVERFLOW_AXES
	int8_t overflow_x;
	int8_t overflow_y;
#else
	static constexpr int8_t overflow_x = 0, overflow_y = 0;
#endif
#if GEA_CSS_MASK
	int16_t mask_right_fade_width;
#else
	static constexpr int16_t mask_right_fade_width = 0;
#endif
#if GEA_CSS_IMAGE_FIT
	int8_t image_fit;
#else
	static constexpr int8_t image_fit = 0;
#endif
	// CSS `backface-visibility`: 0 = visible (default), 1 = hidden. When hidden, a
	// flat element's entire painted subtree is culled when its back faces the viewer.
	// A preserve-3d element keeps its descendants' individual visibility.
#if GEA_CSS_TRANSFORMS
	int8_t backface_hidden;
#else
	static constexpr int8_t backface_hidden = 0;
#endif
#if GEA_CSS_VISIBILITY
	int8_t visibility;
#else
	static constexpr int8_t visibility = 0;
#endif // 0 visible, 1 hidden, 2 collapse (inherited)
	// CSS `text-decoration` — 0 = none (default), 1 = underline, 2 =
	// line-through. The text renderer paints a font-size-relative line at
	// the appropriate y-offset for each decorated run.
#if GEA_CSS_TEXT_DECORATION
	int8_t text_decoration;
#else
	static constexpr int8_t text_decoration = 0;
#endif
	// CSS `text-transform` — 0 = none, 1 = uppercase, 2 = lowercase,
	// 3 = capitalize. Rendering applies this without mutating Node::text.
#if GEA_CSS_TEXT_TRANSFORM
	int8_t text_transform;
#else
	static constexpr int8_t text_transform = 0;
#endif
	// CSS `letter-spacing` in hundredths of a layout pixel (0 = normal). Lengths
	// (px, em, ...) resolve when the declaration applies, so the inherited value
	// is the computed absolute length, as CSS specifies. Text measurement adds
	// it after every character, which is what renderers draw.
#if GEA_CSS_LETTER_SPACING
	int16_t letter_spacing;
#else
	static constexpr int16_t letter_spacing = 0;
#endif
	// CSS `white-space`: 0 normal, 1 nowrap, 2 pre, 3 pre-wrap, 4 pre-line,
	// 5 break-spaces. Inherited; space preservation and soft wrapping differ.
#if GEA_CSS_WHITE_SPACE
	int8_t white_space;
#else
	static constexpr int8_t white_space = 0;
#endif
	// CSS `text-overflow` — 0 = clip (default), 1 = ellipsis. Only consulted
	// when the line cannot wrap (white-space: nowrap): an overflowing single
	// line is truncated at a glyph boundary and an ASCII "..." is appended so
	// the visible run fits within the content width. Not inherited.
#if GEA_CSS_TEXT_OVERFLOW
	int8_t text_overflow;
#else
	static constexpr int8_t text_overflow = 0;
#endif
	// Compiler-proven unsigned ranges need one byte load, with no unpacking.
	// Group these bytes so narrowing does not merely create alignment holes.
#if GEA_CSS_BORDER_COLORS && GEA_CSS_U8_BORDER_FLAGS
	uint8_t border_color_flags = 0;
#elif !GEA_CSS_BORDER_COLORS
	static constexpr uint8_t border_color_flags = 0;
#endif
#if GEA_CSS_GAP && GEA_CSS_U8_GAP
	uint8_t gap;
#elif !GEA_CSS_GAP
	static constexpr int16_t gap = 0;
#endif
#if GEA_CSS_FLEX_FACTORS && GEA_CSS_U8_FLEX
	uint8_t flex, flex_shrink;
#elif !GEA_CSS_FLEX_FACTORS
	static constexpr int16_t flex = 0, flex_shrink = 1;
#endif
#if GEA_CSS_PADDING && GEA_CSS_U8_PADDING
	uint8_t padding[4];
#elif !GEA_CSS_PADDING
	static constexpr int16_t padding[4] = {};
#endif
#if GEA_CSS_BORDER_WIDTHS && GEA_CSS_U8_BORDER
	uint8_t border_width;
#elif !GEA_CSS_BORDER_WIDTHS
	static constexpr int16_t border_width = 0;
#endif
#if GEA_CSS_U8_RADIUS && (GEA_CSS_RADIUS_COUNT != 1 || GEA_CSS_TEXT_ALIGN)
	uint8_t border_radius[GEA_CSS_RADIUS_COUNT];
#endif
#if GEA_CSS_U8_FONT
	uint8_t font_size;
#endif


	// CSS `pointer-events` — 0 = auto (default), 1 = none. A `none` node is never
	// the target of a pointer event and its subtree is skipped in hit-testing, so
	// clicks pass through to whatever is painted behind it (e.g. a decorative
	// overlay image over interactive controls). Default 0 via zero-init.
#if GEA_CSS_POINTER_EVENTS
	int8_t pointer_events;
#else
	static constexpr int8_t pointer_events = 0;
#endif

	// Handle into the shared RareStyle pool for cold/rarely-used style fields
	// (grid tracks, gradients, transforms, shadows, …) that most nodes never set.
	// -1 = none, so a plain styled node pays 2 bytes instead of inlining ~200 B.
	// Read via rstyle(style), write via rstyleMut(style). Aggregate-friendly: this
	// is the only member with a default initializer; the rest stay zero-init.
#if !GEA_CSS_RARE_STYLE
	static constexpr int16_t rare_style = -1;
#elif GEA_EMBEDDED_RARE_STYLE_INLINE
	// Compiler-driven hot placement: the rare fields live inline (direct load, same cache
	// line — spine's access pattern), no rstyle() pool indirection per node. rare_style is
	// kept but vestigial (always -1) so pool-handle call sites compile as harmless no-ops;
	// the embedded `rare` is copied/freed with the ComputedStyle by struct assignment.
	RareStyle rare;
	int16_t rare_style = -1;
#else
	int16_t rare_style = -1;
#endif
};

	// (RareStyle is defined above ComputedStyle so it can be embedded inline when
	// GEA_EMBEDDED_RARE_STYLE_INLINE is set; the pool below is used only when it isn't.)
	class RareStylePool {
	public:
		RareStyle &operator[](std::size_t index)
		{
#if GEA_EMBEDDED_RARE_STYLE_SRAM_POOL_ENTRIES > 0
			if (index < usedSram_) return sram_[index];
			return spill_[index - usedSram_];
#else
			return spill_[index];
#endif
		}

		const RareStyle &operator[](std::size_t index) const
		{
#if GEA_EMBEDDED_RARE_STYLE_SRAM_POOL_ENTRIES > 0
			if (index < usedSram_) return sram_[index];
			return spill_[index - usedSram_];
#else
			return spill_[index];
#endif
		}

		std::size_t size() const
		{
#if GEA_EMBEDDED_RARE_STYLE_SRAM_POOL_ENTRIES > 0
			return usedSram_ + spill_.size();
#else
			return spill_.size();
#endif
		}

		void emplace_back()
		{
#if GEA_EMBEDDED_RARE_STYLE_SRAM_POOL_ENTRIES > 0
			if (usedSram_ < static_cast<std::size_t>(GEA_EMBEDDED_RARE_STYLE_SRAM_POOL_ENTRIES)) {
				sram_[usedSram_++] = RareStyle{};
				return;
			}
#endif
			spill_.emplace_back();
		}

		void clear()
		{
#if GEA_EMBEDDED_RARE_STYLE_SRAM_POOL_ENTRIES > 0
			for (std::size_t i = 0; i < usedSram_; ++i) sram_[i] = RareStyle{};
			usedSram_ = 0;
#endif
			spill_.clear();
		}

	private:
#if GEA_EMBEDDED_RARE_STYLE_SRAM_POOL_ENTRIES > 0
		RareStyle sram_[GEA_EMBEDDED_RARE_STYLE_SRAM_POOL_ENTRIES]{};
		std::size_t usedSram_ = 0;
#endif
		std::deque<RareStyle> spill_;
	};

	// RareStyle accessors. rstyle() returns a read-only view (a shared zero default
// when the node has no RareStyle), so reads work from a const ComputedStyle&
// with no node id. rstyleMut() allocates a pool entry on first write. The
// compiler flags every write site (can't assign to the const rstyle() result).
	// The shared cold-style pool. Defined inline HERE (not out-of-line in style.cpp) so
	// the hot read path rstyle() inlines to a branch + pool index at every call site.
// An out-of-line call per per-frame style-field read (transform projection, reproject
// patch, dirty scan) was a measured regression on the spinning css-3d-cube: the
// RareStyle split moved transform/gradient fields off the hot ComputedStyle struct, so
// every `style.transform_*` read became a function call. The static local is one shared
// instance across TUs (inline-function rule); rstyleMut/release/reset (style.cpp) use it.
#if !GEA_CSS_RARE_STYLE
inline constexpr RareStyle kRareStyleZero{};
inline const RareStyle &rstyle(const ComputedStyle &style) { (void)style; return kRareStyleZero; }
#elif GEA_EMBEDDED_RARE_STYLE_INLINE
// Inline-embedded rare fields: rstyle() is a direct member access — no pool, no branch, no
// separate cache line (spine's access pattern). rstyleMut/release/reset are still defined
// out-of-line in style.cpp (their bodies #if'd) because rstyleMut also invalidates the
// transform-scan cache, which this header can't reach.
inline const RareStyle &rstyle(const ComputedStyle &style) { return style.rare; }
#else
inline RareStylePool &rareStylePool()
{
	static RareStylePool pool;
	return pool;
}
// Shared zero default for nodes with no RareStyle. Namespace-scope inline (C++17)
// so the hot rstyle() read has no function-local-static init guard to check per call.
inline const RareStyle kRareStyleZero{};
inline const RareStyle &rstyle(const ComputedStyle &style)
{
	if (style.rare_style < 0) return kRareStyleZero;
	return rareStylePool()[static_cast<std::size_t>(style.rare_style)];
}
#endif
RareStyle &rstyleMut(ComputedStyle &style);
void releaseRareStyle(int16_t &handle);  // frees the entry (or no-op when embedded)
void resetRareStylePool();               // drops all entries (or no-op when embedded)

// A column-count or column-width is set (CSS Multi-column): the cheap test
// the per-node paint and replay paths make before calling across units into
// LayoutEngine::multicolContainer. Folds to false without the family.
inline bool styleHasColumns(const ComputedStyle &style)
{
	return GEA_CSS_MULTICOL && (rstyle(style).column_count > 0 || rstyle(style).column_width > 0);
}

inline bool styleHasBackgroundImage(const ComputedStyle &style)
{
	const auto &rare = rstyle(style);
	return style.bg_fill != 0 || rare.bg_radial_gradient || rare.bg_overlay_gradient || rare.bg_grid_axes || rare.bg_image_list >= 0;
}

// CSS border-style, one bit per side: set = a style that draws (solid, double,
// dashed, groove, ...), clear = none/hidden, which is the initial value. As in
// CSS, a side whose style is none has a used border width of 0 whatever
// border-width says, so `border-width: 2px` alone draws nothing and takes no
// space. The bits sit in spare bits of border_color_flags rather than in a new
// field: every declaration that can set a style (border, border-<side>,
// border-style, border-<side>-style) also enables css-border-colors, so a build
// without that field can never give a border a style, and its borders are 0.
#if GEA_CSS_BORDER_COLORS && GEA_CSS_U8_BORDER_FLAGS
// Without side borders only bit 4 (literal common color) is used.
inline constexpr unsigned kBorderStyleFlagShift = 0;
#else
// Bits 0..8 hold the side color bindings.
inline constexpr unsigned kBorderStyleFlagShift = 9;
#endif
inline constexpr unsigned kBorderStyleFlagMask = 0xFu << kBorderStyleFlagShift;

inline bool borderSideHasStyle(const ComputedStyle &style, int side)
{
#if GEA_CSS_BORDER_COLORS
	return (style.border_color_flags >> (kBorderStyleFlagShift + (side & 3))) & 1u;
#else
	(void)style; (void)side;
	return false;
#endif
}

// Bits 0..3 of the result: which sides have a style that draws.
inline unsigned borderStyleSides(const ComputedStyle &style)
{
#if GEA_CSS_BORDER_COLORS
	return (style.border_color_flags & kBorderStyleFlagMask) >> kBorderStyleFlagShift;
#else
	(void)style;
	return 0;
#endif
}

// side < 0 sets every side. Returns whether anything changed.
inline bool setBorderSideStyle(ComputedStyle &style, int side, bool draws)
{
#if GEA_CSS_BORDER_COLORS
	const unsigned bits = (side < 0 ? 0xFu : 1u << (side & 3)) << kBorderStyleFlagShift;
	const unsigned previous = style.border_color_flags;
	const unsigned next = draws ? previous | bits : previous & ~bits;
	if (next == previous) return false;
	style.border_color_flags = static_cast<decltype(style.border_color_flags)>(next);
	return true;
#else
	(void)style; (void)side; (void)draws;
	return false;
#endif
}

// The width border-width set, before border-style is taken into account.
inline int declaredBorderWidth(const ComputedStyle &style, int side)
{
#if GEA_CSS_SIDE_BORDERS
	const int specific = rstyle(style).border_side_width[side];
	return specific > style.border_width ? specific : style.border_width;
#else
	(void)side;
	return style.border_width;
#endif
}

// Authored inheritance stays in the property override; ComputedStyle always
// contains resolved device-pixel widths, so descendants never re-evaluate em.
inline constexpr int kInheritedBorderWidth = -1;
// The used width: 0 on a side whose border-style is none.
inline int computedBorderWidth(const ComputedStyle &style, int side)
{
	return borderSideHasStyle(style, side) ? declaredBorderWidth(style, side) : 0;
}

// The width every side draws when all four sides draw the same common border,
// else 0 (sides that differ go through the per-side border path).
inline int uniformBorderWidth(const ComputedStyle &style)
{
	return borderStyleSides(style) == 0xFu ? style.border_width : 0;
}

inline bool setComputedBorderWidth(ComputedStyle &style, int side, int value, const ComputedStyle *parent)
{
#if GEA_CSS_BORDER_WIDTHS
#if GEA_CSS_SIDE_BORDERS
	int widths[4];
	for (int i = 0; i < 4; ++i) {
		widths[i] = declaredBorderWidth(style, i);
		if (side < 0 || side == i)
			widths[i] = value == kInheritedBorderWidth ? (parent ? computedBorderWidth(*parent, i) : 0) : value;
	}
	const bool uniform = side < 0 && widths[0] == widths[1] && widths[0] == widths[2] && widths[0] == widths[3];
	// A side can override a wider common border with a narrower or zero edge.
	// Materialize the other sides before clearing that common width.
	const int common = side < 0 ? (uniform ? widths[0] : 0) : (widths[side] < style.border_width ? 0 : style.border_width);
	bool changed = common != style.border_width;
	int stored[4];
	for (int i = 0; i < 4; ++i) {
		stored[i] = side < 0 ? (uniform ? 0 : widths[i]) : (common != style.border_width || side == i ? widths[i] : rstyle(style).border_side_width[i]);
		changed |= stored[i] != rstyle(style).border_side_width[i];
	}
	if (!changed) return false;
	style.border_width = common;
	bool needsRare = false;
	for (int i = 0; i < 4; ++i) needsRare |= stored[i] != rstyle(style).border_side_width[i];
	if (needsRare) {
		auto &rare = rstyleMut(style);
		for (int i = 0; i < 4; ++i) rare.border_side_width[i] = stored[i];
	}
	return true;
#else
	if (side >= 0) return false;
	const int width = value == kInheritedBorderWidth ? (parent ? computedBorderWidth(*parent, 0) : 0) : value;
	if (width == style.border_width) return false;
	style.border_width = width;
	return true;
#endif
#else
	(void)style; (void)side; (void)value; (void)parent;
	return false;
#endif
}

inline bool setBorderColorBinding(ComputedStyle &style, int side, bool current)
{
#if GEA_CSS_BORDER_COLORS
#if GEA_CSS_SIDE_BORDERS
	const unsigned previous = style.border_color_flags;
	unsigned next;
	// The shorthand resets every side's color; border-style bits stay.
	if (side < 0) next = (previous & kBorderStyleFlagMask) | (current ? 0u : 16u);
	else {
		next = previous | (1u << side);
		if (current) next |= 1u << (side + 5);
		else next &= ~(1u << (side + 5));
	}
	if (next == previous) return false;
	style.border_color_flags = static_cast<uint16_t>(next);
	return true;
#else
	if (side >= 0) return false;
	const unsigned next = (style.border_color_flags & kBorderStyleFlagMask) | (current ? 0u : 16u);
	if (next == style.border_color_flags) return false;
	style.border_color_flags = static_cast<uint16_t>(next);
	return true;
#endif
#else
	(void)style; (void)side; (void)current;
	return false;
#endif
}

inline bool borderColorIsCurrent(const ComputedStyle &style, int side = -1)
{
#if GEA_CSS_SIDE_BORDERS
	const unsigned flags = style.border_color_flags;
	if (side >= 0 && (flags & (1u << side))) return flags & (1u << (side + 5));
	return !(flags & 16u);
#else
	(void)side;
	return !(style.border_color_flags & 16u);
#endif
}

inline style_color_t borderPaintColor(const ComputedStyle &style, int side = -1)
{
#if GEA_CSS_SIDE_BORDERS
	if (borderColorIsCurrent(style, side)) return style.text_color;
	return side >= 0 && (style.border_color_flags & (1u << side))
	    ? rstyle(style).border_side_color[side] : style.border_color;
#else
	return borderColorIsCurrent(style, side) ? style.text_color : style.border_color;
#endif
}

inline uint8_t borderPaintAlpha(const ComputedStyle &style, int side = -1)
{
#if GEA_CSS_SIDE_BORDERS
	if (borderColorIsCurrent(style, side)) return style.text_alpha;
	return side >= 0 && (style.border_color_flags & (1u << side))
	    ? rstyle(style).border_side_alpha[side] : style.border_alpha;
#else
	return borderColorIsCurrent(style, side) ? style.text_alpha : style.border_alpha;
#endif
}

inline bool borderColorsDiffer(const ComputedStyle &style)
{
#if GEA_CSS_SIDE_BORDERS
	for (int side = 1; side < 4; ++side)
		if (borderPaintColor(style, side) != borderPaintColor(style, 0) ||
		    borderPaintAlpha(style, side) != borderPaintAlpha(style, 0)) return true;
	return false;
#else
	(void)style;
	return false;
#endif
}

inline bool borderUsesCurrentColor(const ComputedStyle &style)
{
#if GEA_CSS_SIDE_BORDERS
	for (int side = 0; side < 4; ++side)
		if (computedBorderWidth(style, side) > 0 && borderColorIsCurrent(style, side)) return true;
	return false;
#else
	return computedBorderWidth(style, 0) > 0 && borderColorIsCurrent(style);
#endif
}

// Layout boxes include padding and borders. CSS width/height can select either
// the content box or border box, but child origins always use these insets.
inline int boxInset(const ComputedStyle &style, int side)
{
	return style.padding[side] + computedBorderWidth(style, side);
}
inline int boxInsets(const ComputedStyle &style, bool horizontal)
{
	return horizontal ? boxInset(style, 1) + boxInset(style, 3) : boxInset(style, 0) + boxInset(style, 2);
}
inline int contentSizeToBorderSize(const ComputedStyle &style, int size, bool horizontal)
{
	const int insets = boxInsets(style, horizontal);
	const int result = size + (style.box_sizing == 0 ? insets : 0);
	return result < insets ? insets : result;
}

inline int clampBorderBoxSize(const ComputedStyle &style, int size, bool horizontal)
{
	const int minSize = horizontal ? style.min_width : style.min_height;
	const int maxSize = horizontal ? style.max_width : style.max_height;
	if (maxSize != kUnset) {
		const int limit = contentSizeToBorderSize(style, maxSize, horizontal);
		if (size > limit) size = limit;
	}
	const int floor = contentSizeToBorderSize(style, minSize == kUnset ? 0 : minSize, horizontal);
	return size < floor ? floor : size;
}

inline bool isDisplayNone(const ComputedStyle &style)
{
	return style.display == kDisplayNone;
}

inline bool isDisplayGrid(const ComputedStyle &style)
{
	return GEA_CSS_GRID && style.display == kDisplayGrid;
}

inline bool isFlowRoot(const ComputedStyle &style)
{
	return style.display == kDisplayBlock && (style.display_explicit & kDisplayFlowRoot);
}

// The kTableRole* of a table part, 0 for any other box: one bit test unless it
// is a part.
inline int tableRole(const ComputedStyle &style)
{
	return style.table_part ? rstyle(style).table_role : 0;
}

// inline-block, inline-flex and inline-grid sit on a line like an image, sized
// to their content. Floats and absolutely positioned boxes are blockified.
inline bool isAtomicInline(const ComputedStyle &style)
{
	return (style.display_explicit & kDisplayInline) && (style.display != kDisplayBlock || (style.display_explicit & kDisplayFlowRoot)) &&
	    !style.float_side && !isOutOfFlowPosition(style.position);
}

// An authored display: inline, which makes any element an inline box like a
// <span>.
inline bool isInlineBoxDisplay(const ComputedStyle &style)
{
	return style.display == kDisplayBlock && (style.display_explicit & (kDisplayInline | kDisplayFlowRoot)) == kDisplayInline;
}

inline bool usesRowLayout(const ComputedStyle &style)
{
	// `flex-direction` applies to FLEX CONTAINERS, and to nothing else --
	// CSS Flexbox Level 1 SS5.1 states its "Applies to:" as exactly that. On a
	// block container the property still computes, but it has no effect: block
	// boxes stack in the block direction whatever it says. A browser lays
	// `<div style="flex-direction: row">` out as a column, and so does this.
	//
	// Non-grid/non-none nodes (block included) all run through FlexLayoutPass
	// (LayoutEngine::layoutChildren), which is an implementation detail of how
	// block flow is computed here, not a licence to read a flex property on a
	// box that is not a flex container. Honouring it regardless of `display`
	// meant seven authored sites got a row a browser would never give them;
	// each now says `display: flex`, which is what it always meant.
	if (style.display != kDisplayFlex) return false;
	// Within a flex container the property means what it says, and its initial
	// value is `row` -- so an unstated direction on `display: flex` is a row.
	return style.flex_direction_explicit ? style.flex_direction == 1 : true;
}

// Keep specified axes separate: changing the other axis must undo CSS's
// visible->auto / clip->hidden computed-value conversion.
inline bool isScrollableOverflow(int value) { return value == 1 || value == 2; }
inline int usedOverflow(int axis, int other)
{
	return isScrollableOverflow(other) ? (axis == 0 ? 2 : axis == 3 ? 1 : axis) : axis;
}
#if GEA_CSS_OVERFLOW_AXES
inline int overflowX(const ComputedStyle &style) { return usedOverflow(style.overflow_x, style.overflow_y); }
inline int overflowY(const ComputedStyle &style) { return usedOverflow(style.overflow_y, style.overflow_x); }
#else
// A single-axis shorthand gives both axes exactly this value. The existing
// helpers become one direct field read, with no axis-coupling computation.
inline int overflowX(const ComputedStyle &style) { return style.overflow; }
inline int overflowY(const ComputedStyle &style) { return style.overflow; }
#endif
inline int8_t aggregateOverflow(int8_t overflowX, int8_t overflowY)
{
	const int x = usedOverflow(overflowX, overflowY), y = usedOverflow(overflowY, overflowX);
	if (x == 2 || y == 2) return 2;
	if (x == 1 || y == 1) return 1;
	return x == 3 || y == 3 ? 3 : 0;
}
inline bool overflowEstablishesContext(const ComputedStyle &style)
{
	return isScrollableOverflow(overflowX(style)) || isScrollableOverflow(overflowY(style));
}
// Grouping effects force the used transform-style to flat.
inline bool preserves3D(const ComputedStyle &style)
{
#if GEA_CSS_TRANSFORMS
	const auto &rare = rstyle(style);
	return rare.transform_preserve_3d && style.opacity == 255 &&
	    !isScrollableOverflow(overflowX(style)) && !isScrollableOverflow(overflowY(style)) &&
	    !rare.filter_present && !rare.filter_blur_radius && !(rare.containment & 16) &&
	    !style.mask_right_fade_width;
#else
	(void)style;
	return false;
#endif
}
inline bool scrollsOverflowX(const ComputedStyle &style)
{
#if GEA_CSS_SCROLLING
	return overflowX(style) == 2;
#else
	(void)style;
	return false;
#endif
}
inline bool scrollsOverflowY(const ComputedStyle &style)
{
#if GEA_CSS_SCROLLING
	return overflowY(style) == 2;
#else
	(void)style;
	return false;
#endif
}

// True when some side draws a border that the uniform common-border path cannot:
// a per-side width, or a common width on only the sides that have a style.
inline bool hasSideBorder(const ComputedStyle &style)
{
#if GEA_CSS_SIDE_BORDERS
	const unsigned sides = borderStyleSides(style);
	if (sides == 0) return false;
	if (style.border_width > 0 && sides != 0xFu) return true;
#if !GEA_EMBEDDED_RARE_STYLE_INLINE
	// Pooled mode: no entry => no per-side borders. Inline mode never assigns a
	// handle (the fields live in the style itself), so the guard would drop every
	// side border there.
	if (style.rare_style < 0) return false;
#endif
	const RareStyle &r = rstyle(style);
	for (int side = 0; side < 4; ++side)
		if (r.border_side_width[side] > 0 && (sides & (1u << side))) return true;
	return false;
#else
	(void)style;
	return false;
#endif
}

// How far an outer box-shadow can paint outside the border box.
// The colour and alpha glyphs are filled with: -webkit-text-fill-color when
// set, else `color`.
inline style_color_t glyphFillColor(const ComputedStyle &style)
{
	return style.text_fill_set ? style.text_fill_color : style.text_color;
}

inline uint8_t glyphFillAlpha(const ComputedStyle &style)
{
	return style.text_fill_set ? style.text_fill_alpha : style.text_alpha;
}

inline int boxShadowExtent(const ComputedStyle &style)
{
	const RareStyle &r = rstyle(style);
	if (r.box_shadow_inset || r.box_shadow_alpha == 0) return 0;
	const int ox = r.box_shadow_offset_x < 0 ? -r.box_shadow_offset_x : r.box_shadow_offset_x;
	const int oy = r.box_shadow_offset_y < 0 ? -r.box_shadow_offset_y : r.box_shadow_offset_y;
	const int reach = r.box_shadow_spread + (r.box_shadow_blur_radius > 0 ? r.box_shadow_blur_radius : 0) + (ox > oy ? ox : oy);
	return reach > 0 ? reach : 0;
}

inline bool hasAnyBorder(const ComputedStyle &style)
{
	return uniformBorderWidth(style) > 0 || hasSideBorder(style);
}

constexpr uint8_t kBorderStyleDashed = 5;
constexpr uint8_t kBorderStyleDotted = 6;
// border-style none/hidden. Never stored in border_relief (which keeps 0 there);
// it clears the side's bit in border_color_flags (see borderSideHasStyle).
constexpr uint8_t kBorderStyleNone = 7;

inline bool isShadedBorderRelief(int value) { return value >= 1 && value <= 4; }

inline bool hasBorderRelief(const ComputedStyle &style)
{
	const auto &r = rstyle(style);
	return isShadedBorderRelief(r.border_relief[0]) || isShadedBorderRelief(r.border_relief[1]) ||
	       isShadedBorderRelief(r.border_relief[2]) || isShadedBorderRelief(r.border_relief[3]);
}

// CSS border-style of one side (see RareStyle::border_relief for the codes).
inline int borderSideStyle(const ComputedStyle &style, int side)
{
	return rstyle(style).border_relief[side & 3];
}

// True when any side is dashed or dotted.
inline bool hasBrokenBorderStyle(const ComputedStyle &style)
{
	for (int side = 0; side < 4; ++side) {
		const int value = borderSideStyle(style, side);
		if (value == kBorderStyleDashed || value == kBorderStyleDotted) return true;
	}
	return false;
}

#ifndef GEA_EMBEDDED_SHARED_STYLES
#define GEA_EMBEDDED_SHARED_STYLES 0
#endif

struct LayoutBox {
	int16_t x, y;
	layout_extent_t width, height; // see kMaxLayoutExtent

	// Inline formatting: x offset, inside this box's content area, at which the
	// run's FIRST line starts. A text run that begins part-way along a line box
	// (after a <strong>, say) and wraps keeps a full-content-width box so its
	// continuation lines are wrapped and drawn at the block's left edge, while
	// its first line is indented to the pen position it inherited. Zero for
	// every box that starts its own line, which is every box outside an inline
	// formatting row.
	int16_t inline_indent = 0;
	// The hypothetical block-start margin edge of an out-of-flow child,
	// relative to its static-position parent. Capture before relative offsets
	// and absolute-coordinate conversion; retained refresh reuses this anchor.
	#if !GEA_EMBEDDED_SHARED_STYLES
	int16_t static_block_start = 0;
	#endif
	// line-clamp: bit 0 when the box lies after an ancestor's clamp point, which
	// hides it; bit 1 on the text run whose last painted line ends before the
	// clamp point and carries the block ellipsis. Like line_clamp_lines below
	// it sits in padding.
#if GEA_CSS_LINE_CLAMP
	uint8_t line_clamp_hidden = 0;
	// 1 on a container whose last layout applied a line clamp, so a layout that
	// no longer clamps clears the state left on its descendants. Sits in padding.
	uint8_t line_clamp_owner = 0;
#else
	static constexpr uint8_t line_clamp_hidden = 0;
	static constexpr uint8_t line_clamp_owner = 0;
#endif

	int16_t previous_x, previous_y;
#if GEA_CSS_LINE_CLAMP
	// line-clamp: a text run its container's clamp point cuts paints only
	// this many lines. 0 paints them all.
	int16_t line_clamp_lines = 0;
#else
	static constexpr int16_t line_clamp_lines = 0;
#endif
	layout_extent_t previous_width, previous_height;

	// Scroll geometry must be 32-bit: a <virtual-list> scrolls over a virtual
	// content height of itemCount * rowHeight (e.g. 5000 * 259 ≈ 1.29M px),
	// which overflows int16_t. Truncation made scroll_content_height wrap
	// negative, so scrollMaxY clamped to 0 and the list refused to scroll.
#if GEA_CSS_SCROLLING
	int32_t scroll_x;
	int32_t scroll_y;
	int32_t scroll_content_width;
	int32_t scroll_content_height;
	int32_t previous_scroll_x;
	int32_t previous_scroll_y;
#else
	static constexpr int32_t scroll_x = 0;
	static constexpr int32_t scroll_y = 0;
	static constexpr int32_t scroll_content_width = 0;
	static constexpr int32_t scroll_content_height = 0;
	static constexpr int32_t previous_scroll_x = 0;
	static constexpr int32_t previous_scroll_y = 0;
#endif

	// Intra-pass layout memo: the flex engine re-measures whole subtrees after
	// every parent resize (repositionChildren -> measureChildren -> layoutNode),
	// visiting nodes ~100x per pass on nested-flex trees. layoutNode() skips a
	// node already laid out THIS pass with the same available box. Two slots
	// (MRU order) because flex items alternate between the parent's measure
	// avail and their basis/grown avail — a single slot thrashes on exactly
	// that pattern. Both hit-validity bytes live in scratch cleared on every
	// beginLayoutPass(), so there is no generation counter or rollover scan.
	// Only the last available box and its validity survive the pass: scoped
	// relayout and absolute containing blocks need them across frames. The
	// legacy memo_pass field stores that validity (0 or 1), not a generation.
	// Result dimensions and the second available box remain pass-local.
	#if !GEA_EMBEDDED_SHARED_STYLES
	int16_t memo_avail_w;
	int16_t memo_avail_h;
	uint16_t memo_pass;
	uint8_t static_block_axis = 0;  // 0: unavailable, 1: y, 2: x
	#endif
};

struct RenderState {
#if GEA_CSS_TRANSFORMS
	int16_t previous_rotate_angle;
	int32_t previous_rotate_axis_x, previous_rotate_axis_y, previous_rotate_axis_z;
	int16_t previous_scale_x, previous_scale_y, previous_scale_z;
	int16_t previous_transform_rotate;
	int16_t previous_transform_rotate_x;
	int16_t previous_transform_rotate_y;
	int16_t previous_translate_x, previous_translate_y, previous_translate_z;
	int16_t previous_translate_x_percent, previous_translate_y_percent;
	uint8_t previous_transform_translate_outer_axes;
	int32_t previous_transform_translate_x;
	int32_t previous_transform_translate_y;
	int32_t previous_transform_translate_z;
	int32_t previous_transform_translate_x_percent;
	int32_t previous_transform_translate_y_percent;
	int16_t previous_transform_scale_x;
	int16_t previous_transform_scale_y;
	int16_t previous_transform_scale_z;
	int32_t previous_transform_origin_x;
	int32_t previous_transform_origin_y;
	int16_t previous_perspective;
	int32_t previous_perspective_origin_x;
	int32_t previous_perspective_origin_y;
	uint8_t previous_transformable_box;
#else
	static constexpr int16_t previous_rotate_angle = 0;
	static constexpr int32_t previous_rotate_axis_x = 0;
	static constexpr int32_t previous_rotate_axis_y = 0;
	static constexpr int32_t previous_rotate_axis_z = 1000000;
	static constexpr int16_t previous_scale_x = 1000;
	static constexpr int16_t previous_scale_y = 1000;
	static constexpr int16_t previous_scale_z = 1000;
	static constexpr int16_t previous_transform_rotate = 0;
	static constexpr int16_t previous_transform_rotate_x = 0;
	static constexpr int16_t previous_transform_rotate_y = 0;
	static constexpr int16_t previous_translate_x = 0;
	static constexpr int16_t previous_translate_y = 0;
	static constexpr int16_t previous_translate_z = 0;
	static constexpr int16_t previous_translate_x_percent = 0;
	static constexpr int16_t previous_translate_y_percent = 0;
	static constexpr uint8_t previous_transform_translate_outer_axes = 0;
	static constexpr int32_t previous_transform_translate_x = 0;
	static constexpr int32_t previous_transform_translate_y = 0;
	static constexpr int32_t previous_transform_translate_z = 0;
	static constexpr int32_t previous_transform_translate_x_percent = 0;
	static constexpr int32_t previous_transform_translate_y_percent = 0;
	static constexpr int16_t previous_transform_scale_x = 1000;
	static constexpr int16_t previous_transform_scale_y = 1000;
	static constexpr int16_t previous_transform_scale_z = 1000;
	static constexpr int32_t previous_transform_origin_x = 500;
	static constexpr int32_t previous_transform_origin_y = 500;
	static constexpr int16_t previous_perspective = 0;
	static constexpr int32_t previous_perspective_origin_x = 500;
	static constexpr int32_t previous_perspective_origin_y = 500;
	static constexpr uint8_t previous_transformable_box = 0;
#endif
#if GEA_CSS_FILTERS
	int16_t previous_filter_blur_radius;
#else
	static constexpr int16_t previous_filter_blur_radius = 0;
#endif

	uint8_t dirty : 1;
	// Only owned canvas pixels changed; style and geometry invalidation clear this.
	uint8_t canvas_pixels_only_dirty : 1;
#if GEA_CSS_SCROLLING
	uint8_t scroll_dirty : 1;
#else
	static constexpr uint8_t scroll_dirty = 0;
#endif
#if GEA_CSS_SCROLLING
	uint8_t non_scroll_dirty : 1;
#else
	static constexpr uint8_t non_scroll_dirty = 0;
#endif
	// Set alongside `dirty` when the change can affect GEOMETRY (layout
	// property, box-changing text, structural mutation). Paint-only dirt (a
	// background/color class toggle, stable-box text) leaves it clear, letting
	// the refresh skip the relayout pass entirely and letting the scoped
	// relayout compute its LCA over geometry-relevant nodes only. Cleared with
	// `dirty`.
	uint8_t layout_dirty : 1;
#if GEA_CSS_TRANSFORMS
	uint8_t transform_dirty : 1;
#else
	static constexpr uint8_t transform_dirty = 0;
#endif
	uint8_t bg_recolor_pending : 1;
	// Tree::setText pre-measures incoming text and sets this flag when the
	// update is safe for the retained/direct-replay path: absolute text may
	// update its measured bbox out of flow, while in-flow text must keep the
	// same layout box (e.g. fixed-width temperature readouts). Cleared on
	// LayoutSnapshot::capture() so it's always either freshly set by setText
	// in the current frame or absent.
	uint8_t text_layout_stable : 1;
	// Glyph-incremental text dirty (set by Tree::setText): when a content-only text
	// change keeps the same layout box and only a middle run of glyphs differs
	// (e.g. a ticking counter "58"->"57", a clock), the dirty collector flushes only
	// [text_dirty.x0, text_dirty.x1] across the node's height instead of the whole
	// box. A 26vmin badge re-render then copies just the changed digits (~one glyph)
	// rather than ~the whole panel width, so it fits a TE-locked frame's slack.
	// Cleared with text_layout_stable each frame (LayoutSnapshot::capture).
	uint8_t text_partial_dirty : 1;
	// This box SHARES a line box with other inline content, so it was placed on
	// that line's baseline (FlexLayoutPass::placeLineItems). TextRenderer::record
	// then draws the run at its baseline instead of centring the string's ink in
	// the line advance: ink centring shifts by however far that particular string's
	// glyphs reach, so runs of different words — or different fonts — on one line
	// end up at different heights. A run that owns its line keeps the centring.
	// Bit 1: the line layout already applied text-align to this box's line, so
	// the run draws start-aligned in its own box.
	uint8_t inline_baseline : 2;
	// This box's text run wraps across its paragraph's line boxes (a <span>
	// transparent to inline flow, or the run inside it). Its box is the whole
	// width of every line it touches, so a background is painted per line by
	// TextRenderer::record instead of over that box.
	uint8_t inline_fragmented : 1;
	// 1 (vertical-lr) or 2 (vertical-rl) on a box its vertical flow laid out
	// in the logical frame and transposed (layout.cpp, VerticalFlow): a text
	// run draws its lines as columns. In the same byte as the bits above.
#if GEA_CSS_WRITING_MODE
	uint8_t vertical_flow : 2;
#else
	static constexpr uint8_t vertical_flow = 0;
#endif
	// Only one paint shortcut may own this scratch space. Mixed changes use
	// the ordinary dirty-region replay. The recolor destination is bg_color.
	union {
		style_color_t bg_recolor_from;
		struct { int16_t x0, x1; } text_dirty;
	};
	// boxShadowExtent at the last snapshot, so a moved or restyled shadow
	// invalidates the pixels it used to cover. Spread, blur and offset are each
	// int16_t, so their sum needs 32 bits.
	int32_t previous_box_shadow_extent;
};

inline bool hadIndividualLinearTransform(const RenderState &s)
{
	return ((s.previous_rotate_angle % 3600) != 0 && (s.previous_rotate_axis_x || s.previous_rotate_axis_y || s.previous_rotate_axis_z)) ||
	       s.previous_scale_x != 1000 || s.previous_scale_y != 1000 || s.previous_scale_z != 1000;
}

// A/B experiment only; the default keeps the existing native Node.style API.
#if GEA_EMBEDDED_SHARED_STYLES
struct SharedStyleRecord {
	ComputedStyle value;
	uint32_t references;
	SharedStyleRecord *next;
};
class NodeStyleStorage {
	SharedStyleRecord *record_;
	ComputedStyle &detach();
public:
	NodeStyleStorage();
	~NodeStyleStorage();
	NodeStyleStorage(const NodeStyleStorage &other);
	NodeStyleStorage &operator=(const NodeStyleStorage &other);
	NodeStyleStorage(NodeStyleStorage &&other) noexcept;
	NodeStyleStorage &operator=(NodeStyleStorage &&other) noexcept;
	const ComputedStyle &read() const { return record_->value; }
	ComputedStyle &write() {
		if (record_->references == 1) return record_->value;
		return detach();
	}
	void reset();
	void intern();
	static std::size_t allocatedBytes();
	static std::size_t allocatedRecords();
	static std::size_t allocatedHeapBytes();
};
#endif

struct Node {
#if defined(GEA_NATIVE_DEBUGGER) && GEA_NATIVE_DEBUGGER
	// Debug-only lifetime identity: recycled engine slots must never retarget
	// a DevTools node handle. Production node size is unchanged.
	uint32_t debugger_identity = 0;
#endif
#if GEA_EMBEDDED_SHARED_STYLES
	NodeStyleStorage sharedStyle_;
	// Group the four-byte ownership handles before the two-byte fields.
	NodeText text;
	const ComputedStyle &computedStyle() const { return sharedStyle_.read(); }
	ComputedStyle &mutableStyle() { return sharedStyle_.write(); }
	void resetComputedStyle() { sharedStyle_.reset(); }
	void internComputedStyle() { sharedStyle_.intern(); }
#else
	[[no_unique_address]] ComputedStyle style;
	const ComputedStyle &computedStyle() const { return style; }
	ComputedStyle &mutableStyle() { return style; }
	void resetComputedStyle();
	void internComputedStyle() {}
#endif
	// Interned tag id; zero is the empty tag. Fits in style's tail padding
	// when the source proof removes the unused alpha fields.
	int16_t tag_id = 0;

	int16_t parent;
	int16_t first_child, last_child;
	int16_t next_sibling, prev_sibling;

	// Index into the shared pool for optional listeners/attributes/styles.
	// -1 means absent and is restored by Node{} / node reuse.
	int16_t rare_data = -1;
#if !GEA_EMBEDDED_SHARED_STYLES
	// Empty structural nodes retain only the four-byte text ownership handle.
	NodeText text;
#endif
#if GEA_UI_IMAGE_NODES
	int16_t image_id;
#else
	static constexpr int16_t image_id = -1;
#endif
	[[no_unique_address]] LayoutBox layout;
	NodeType type;
#if GEA_EMBEDDED_SHARED_STYLES && !GEA_CSS_CUSTOM_PROPERTIES
	// Occupies the alignment byte before RenderState, with direct field access.
	// No separate per-node dependency array is needed when variables are absent.
	bool class_style_tracked = false;
#endif
	RenderState render;
};

// `<window>` is a detached viewport root: its subtree is ordinary tree content
// (reconciled, styled and dispatched like any other), but it takes no part in
// its parent's layout, painting or hit testing -- its computed `display` is
// held at `none` (tree_style.cpp). A host that can show another window lays it
// out as its own root with `Tree::computeLayout(node, w, h)` at that window's
// size; a host that cannot shows nothing of it. The tag table interns "window"
// at index 1 (style.cpp `tagTable`), so the test is one compare.
inline constexpr int16_t kWindowTagId = 1;
inline bool isDetachedRoot(const Node &node) { return node.tag_id == kWindowTagId; }

// Structural DOM nodes never participate in visual layout, regardless of authored styles.
inline bool isLayoutExcluded(const Node &node)
{
	return isStructuralNodeType(node.type) || isDisplayNone(node.computedStyle());
}

// Overflow clips the padding edge on each non-visible axis. Open axes span
// the positive display coordinate range and remain stationary during replay.
#if GEA_CSS_TABLES
// The captions' block extent above a table's rows (NodeRareData::tableCaptionBlock).
int tableCaptionBlock(const Node &node);
#endif
inline void overflowClipBounds(const Node &node, int &x, int &y, int &w, int &h)
{
	const auto &s = node.computedStyle();
	const int left = boxInset(s, 3) - s.padding[3], right = boxInset(s, 1) - s.padding[1];
	int top = boxInset(s, 0) - s.padding[0];
	const int bottom = boxInset(s, 2) - s.padding[2];
#if GEA_CSS_TABLES
	// A table clips its grid, not the captions laid out above it in its box.
	if (tableRole(s) == kTableRoleTable) top += tableCaptionBlock(node);
#endif
	x = overflowX(s) ? node.layout.x + left : 0;
	y = overflowY(s) ? node.layout.y + top : 0;
	w = overflowX(s) ? std::max(0, node.layout.width - left - right) : 32767;
	h = overflowY(s) ? std::max(0, node.layout.height - top - bottom) : 32767;
}

}  // namespace gea::embedded::ui
