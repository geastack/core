// SPDX-License-Identifier: Apache-2.0
#include "style.h"
#include "state_init.h"

#include "css_atom.h"
#include "graphics/font.h"
#include "node.h"
#include "pixel.h"
#include "style_values.h"
#include "tree_state.h"
#include "tree_internal.h"
#include "internal.h"
#include "gradient_space.h"
#include <image.h>
#include "css/engine.h"
#include "refresh_perf.h"
#include "svg_element.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <initializer_list>
#include <new>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#ifdef ESP_PLATFORM
#include "esp_timer.h"
#include "esp_log.h"
#define GEA_STYLE_LOGW(tag, fmt, ...) ESP_LOGW(tag, fmt, ##__VA_ARGS__)
#else
#define GEA_STYLE_LOGW(tag, fmt, ...) std::fprintf(stderr, "[%s] " fmt "\n", tag, ##__VA_ARGS__)
#endif

// Per-recompute-batch profiling that decomposes a recompute into per-node/per-parser
// sub-phases (dumped by endStyleMountBatch when a batch exceeds 50ms). The timers sit
// on hot paths (parseLengthForNode, applyPropertyWithSource, ...) so it's off by
// default; flip to 1 (ESP only — it uses esp_timer) to investigate recompute cost.
#ifndef GEA_RECPROF
#define GEA_RECPROF 0
#endif

// When 1, endStyleMountBatch runs the incremental recompute, then re-runs the full
// recompute and asserts every node's computed style is byte-identical — proving the
// incremental result on-device (where visual inspection over serial isn't possible).
// Costs the full recompute too, so it's a verification build, not a perf build.
#ifndef GEA_INCREMENTAL_VERIFY
#define GEA_INCREMENTAL_VERIFY 0
#endif

#ifndef GEA_CSS_CACHED_STYLE_APPLY_INLINE_OPS
#define GEA_CSS_CACHED_STYLE_APPLY_INLINE_OPS 64
#endif

#ifndef GEA_CSS_ACTIVE_RULE_PLAN_INLINE_CACHE_ENTRIES
#define GEA_CSS_ACTIVE_RULE_PLAN_INLINE_CACHE_ENTRIES 8
#endif

#ifndef GEA_CSS_RULE_CANDIDATE_INLINE_RULES
#define GEA_CSS_RULE_CANDIDATE_INLINE_RULES 32
#endif

#ifndef GEA_CSS_RULE_CANDIDATE_INLINE_CACHE_ENTRIES
#define GEA_CSS_RULE_CANDIDATE_INLINE_CACHE_ENTRIES 16
#endif

#if GEA_CSS_BACKGROUND_IMAGES
// host/image.cpp: an image by asset or file path, as <img src> resolves it.
extern "C" double gea_host_image_acquire_asset_path(const char *path, bool *owned);
#endif

namespace gea::embedded::ui {

namespace {

#if GEA_RECPROF
// TEMP per-recompute-batch profiling: decompose a city/theme switch's ~400ms
// recompute into its per-node sub-phases. Reset + dumped by endStyleMountBatch.
int64_t g_profResetUs = 0, g_profCandUs = 0, g_profApplyUs = 0, g_profVarUs = 0,
        g_profMiscUs = 0, g_profPseudoUs = 0, g_profBodyUs = 0, g_profBgUs = 0, g_profXformUs = 0,
        g_profLenUs = 0, g_profColorUs = 0;
int g_profNodes = 0, g_profApplyCalls = 0, g_profBgCalls = 0, g_profXformCalls = 0,
    g_profLenCalls = 0, g_profColorCalls = 0;
inline int64_t recNow() { return gea::embedded::ui::refreshPerfNowUs(); }
// Last dump line, queryable after the fact (the mount-batch dump fires before a
// USB console can attach on embedded targets). See gea_recprof_last().
char g_recprofLast[420];
#endif

// --- Incremental class-style recompute: dependency tracking ---------------
// During a node's class-style recompute we record every custom-property name it
// resolves (via lookupCustomProperty, which is reached for var() in any property,
// including the node's pseudo-elements and transitively through var()-valued
// custom properties). On a later recompute triggered by a near-root class change
// (e.g. a weather theme switch flipping is-cloud->is-rain, which only mutates the
// shell's --base-*/--accent custom props), endStyleMountBatch walks the subtree and
// recomputes a node only if it was directly mutated, inherits a changed value, or
// references a custom property whose value changed. Nodes that depend on none of
// those keep their existing computed style (identical to a full recompute). A
// GEA_INCREMENTAL_VERIFY build additionally runs the full recompute afterwards and
// asserts every node's style matches, proving equivalence on-device.
#if GEA_CSS_CUSTOM_PROPERTIES
std::vector<CssAtomId> g_nodeRefOverflow;
#endif

struct CssAtomSmallList {
	static constexpr std::uint8_t kInlineCount = 16;
	CssAtomId inlineValues[kInlineCount]{};
	std::vector<CssAtomId> spillValues;
	std::uint8_t inlineCount = 0;
	bool spilled = false;

	std::size_t size() const { return spilled ? spillValues.size() : inlineCount; }
	bool empty() const { return size() == 0; }

	CssAtomId at(std::size_t index) const
	{
		return spilled ? spillValues[index] : inlineValues[index];
	}

	bool contains(CssAtomId value) const
	{
		for (std::size_t i = 0, n = size(); i < n; ++i)
			if (at(i) == value) return true;
		return false;
	}

	void insertUnique(CssAtomId value)
	{
		if (value == kInvalidCssAtom || contains(value)) return;
		if (!spilled && inlineCount < kInlineCount) {
			inlineValues[inlineCount++] = value;
			return;
		}
		if (!spilled) {
			spillValues.assign(inlineValues, inlineValues + inlineCount);
			spilled = true;
		}
		spillValues.push_back(value);
	}

	void erase(CssAtomId value)
	{
		if (spilled) {
			for (auto it = spillValues.begin(); it != spillValues.end(); ++it)
				if (*it == value) {
					spillValues.erase(it);
					return;
				}
			return;
		}
		for (std::uint8_t i = 0; i < inlineCount; ++i) {
			if (inlineValues[i] != value) continue;
			for (std::uint8_t j = i + 1; j < inlineCount; ++j)
				inlineValues[j - 1] = inlineValues[j];
			--inlineCount;
			return;
		}
	}
};

#if GEA_CSS_CUSTOM_PROPERTIES
struct NodeCustomPropRefs {
	static constexpr std::uint8_t kInlineCount = 4;
	static constexpr std::uint16_t kNoOverflow = 0xFFFFu;
	CssAtomId inlineRefs[kInlineCount]{};
	std::uint16_t overflowStart = kNoOverflow;
	std::uint16_t overflowCount = 0;
	std::uint8_t count = 0;
	bool tracked = false;

#if GEA_EMBEDDED_UI_STATE_DYNAMIC_INIT
	// Runtime initialization keeps the overflow sentinel out of .data (see
	// state_init.h).
	NodeCustomPropRefs() { reset(); }
#endif

	void clearForRecompute()
	{
		tracked = true;
		count = 0;
		overflowStart = kNoOverflow;
		overflowCount = 0;
	}

	void reset()
	{
		tracked = false;
		count = 0;
		overflowStart = kNoOverflow;
		overflowCount = 0;
	}

	bool contains(CssAtomId name) const
	{
		for (std::uint8_t i = 0; i < count; ++i)
			if (inlineRefs[i] == name) return true;
		if (overflowStart != kNoOverflow) {
			const std::size_t start = overflowStart;
			const std::size_t end = start + overflowCount;
			for (std::size_t i = start; i < end && i < g_nodeRefOverflow.size(); ++i)
				if (g_nodeRefOverflow[i] == name) return true;
		}
		return false;
	}

	void insert(CssAtomId name)
	{
		if (name == kInvalidCssAtom || contains(name)) return;
		if (count < kInlineCount) {
			inlineRefs[count++] = name;
			return;
		}
		if (overflowStart == kNoOverflow) {
			const std::size_t start = g_nodeRefOverflow.size();
			if (start >= kNoOverflow) return;
			overflowStart = static_cast<std::uint16_t>(start);
			overflowCount = 0;
		}
		g_nodeRefOverflow.push_back(name);
		++overflowCount;
	}

	bool touches(const CssAtomSmallList &changed) const
	{
		if (!tracked || changed.empty()) return false;
		for (std::uint8_t i = 0; i < count; ++i)
			for (std::size_t c = 0, n = changed.size(); c < n; ++c) {
				const CssAtomId changedName = changed.at(c);
				if (changedName == inlineRefs[i]) return true;
			}
		if (overflowStart != kNoOverflow) {
			const std::size_t start = overflowStart;
			const std::size_t end = start + overflowCount;
			for (std::size_t i = start; i < end && i < g_nodeRefOverflow.size(); ++i)
				for (std::size_t c = 0, n = changed.size(); c < n; ++c) {
					const CssAtomId changedName = changed.at(c);
					if (changedName == g_nodeRefOverflow[i]) return true;
				}
		}
		return false;
	}

	std::string debugString() const
	{
		std::string out;
		for (std::uint8_t i = 0; i < count; ++i) {
			out += cssAtomText(inlineRefs[i]);
			out.push_back(' ');
		}
		if (overflowStart != kNoOverflow) {
			const std::size_t start = overflowStart;
			const std::size_t end = start + overflowCount;
			for (std::size_t i = start; i < end && i < g_nodeRefOverflow.size(); ++i) {
				out += cssAtomText(g_nodeRefOverflow[i]);
				out.push_back(' ');
			}
		}
		return out;
	}
};

NodeCustomPropRefs g_nodeRefs[kMaxNodes];
int g_recordingNode = -1;
struct CustomPropertyLookupCache {
	static constexpr std::uint8_t kCapacity = 16;
	int nodeIds[kCapacity]{};
	CssAtomId names[kCapacity]{};
	const NodeCustomProperty *entries[kCapacity]{};
	std::uint8_t hits[kCapacity]{};
	std::uint8_t count = 0;

	void clear()
	{
		count = 0;
	}

	bool lookup(int nodeId, CssAtomId name, const NodeCustomProperty *&out) const
	{
		for (std::uint8_t i = 0; i < count; ++i) {
			if (nodeIds[i] != nodeId || names[i] != name) continue;
			out = hits[i] ? entries[i] : nullptr;
			return true;
		}
		return false;
	}

	void store(int nodeId, CssAtomId name, const NodeCustomProperty *entry)
	{
		if (name == kInvalidCssAtom) return;
		for (std::uint8_t i = 0; i < count; ++i) {
			if (nodeIds[i] != nodeId || names[i] != name) continue;
			entries[i] = entry;
			hits[i] = entry ? 1 : 0;
			return;
		}
		if (count >= kCapacity) return;
		nodeIds[count] = nodeId;
		names[count] = name;
		entries[count] = entry;
		hits[count] = entry ? 1 : 0;
		++count;
	}
};

CustomPropertyLookupCache g_customPropertyLookupCache;
#elif !GEA_EMBEDDED_SHARED_STYLES
bool g_nodeStyleTracked[kMaxNodes]{};
#endif

void clearDynamicLengthExpressionResolutionCache();

inline void clearCustomPropertyLookupCache()
{
#if GEA_CSS_CUSTOM_PROPERTIES
	g_customPropertyLookupCache.clear();
#endif
	clearDynamicLengthExpressionResolutionCache();
}

struct DenseNodeMark {
	// A mark stores batch identity, not a node index. Byte epochs retain direct
	// loads and halve both dense arrays; clear all marks before epoch reuse.
#if GEA_EMBEDDED_UI_STATE_DYNAMIC_INIT
	std::uint8_t marks[kMaxNodes];
	std::uint8_t serial;

	// Runtime initialization keeps the nonzero serial out of .data (see
	// state_init.h); noinline stops the compiler folding it back in.
	__attribute__((noinline)) DenseNodeMark()
	{
		for (std::uint8_t &mark : marks) mark = 0;
		serial = 1;
	}
#else
	std::uint8_t marks[kMaxNodes]{};
	std::uint8_t serial = 1;
#endif

	void clear()
	{
		++serial;
		if (serial == 0) {
			for (std::uint8_t &mark : marks) mark = 0;
			serial = 1;
		}
	}

	void insert(int node)
	{
		if (node < 0 || node >= kMaxNodes) return;
		marks[node] = serial;
	}

	bool contains(int node) const
	{
		return node >= 0 && node < kMaxNodes && marks[node] == serial;
	}
};

DenseNodeMark g_pendingRecomputeMark;
// Nodes whose class change touched a class/tag used as an ancestor matcher in some
// complex selector (e.g. toggling `.open` where `.open .panel {}` exists) — captured
// at setClassName time so both the OLD and NEW class sets are visible. Their entire
// subtree must be recomputed in full (descendant selector matches may have flipped),
// which a custom-property/inheritance diff alone wouldn't catch. Consumed + cleared
// by endStyleMountBatch.
DenseNodeMark g_forceFullSubtreeMark;
#if GEA_INCREMENTAL_VERIFY
std::unordered_set<int> g_incrRecomputedNodes;  // nodes the incremental pass actually recomputed
#endif

inline void recordCustomPropRef(CssAtomId name)
{
#if GEA_CSS_CUSTOM_PROPERTIES
	if (g_recordingNode < 0 || g_recordingNode >= kMaxNodes || name == kInvalidCssAtom) return;
	g_nodeRefs[g_recordingNode].insert(name);
#else
	(void)name;
#endif
}

bool nodeParticipatesInMountedTree(const TreeState &state, int node)
{
	const int root = Tree::instance().mountedRoot();
	if (root < 0) return false;
	for (int current = node; current >= 0 && current < state.nodeCount; current = state.nodes[current].parent) {
		if (current == root) return true;
	}
	return false;
}

bool styleEqualExceptTextPaint(const ComputedStyle &a, const ComputedStyle &b)
{
	const RareStyle &ar = rstyle(a);
	const RareStyle &br = rstyle(b);
	if (a.visibility != b.visibility || a.display != b.display ||
	    a.flex_direction != b.flex_direction ||
	    a.flex_direction_explicit != b.flex_direction_explicit ||
	    a.display_explicit != b.display_explicit ||
	    a.box_sizing != b.box_sizing ||
	    a.float_side != b.float_side ||
	    a.clear_side != b.clear_side ||
	    ar.margin_trim != br.margin_trim ||
	    a.table_part != b.table_part || ar.table_role != br.table_role || ar.border_collapse != br.border_collapse ||
	    ar.border_spacing_x != br.border_spacing_x || ar.border_spacing_y != br.border_spacing_y ||
	    ar.max_lines != br.max_lines ||
	    ar.line_clamp_flags != br.line_clamp_flags ||
	    ar.block_ellipsis != br.block_ellipsis ||
	    ar.column_count != br.column_count ||
	    ar.column_width != br.column_width ||
	    a.writing_mode != b.writing_mode ||
	    a.direction != b.direction ||
	    a.row_gap != b.row_gap ||
	    a.column_gap != b.column_gap ||
	    a.row_gap_percent != b.row_gap_percent ||
	    a.column_gap_percent != b.column_gap_percent ||
	    a.margin_auto != b.margin_auto ||
	    a.order != b.order ||
	    a.flex_wrap != b.flex_wrap ||
	    a.justify_content != b.justify_content ||
	    a.align_items != b.align_items ||
	    a.justify_items != b.justify_items ||
	    ar.aspect_ratio != br.aspect_ratio ||
	    ar.flex_line_count != br.flex_line_count ||
	    ar.justify_self != br.justify_self ||
	    ar.grid_line[0] != br.grid_line[0] ||
	    ar.grid_line[1] != br.grid_line[1] ||
	    ar.grid_line[2] != br.grid_line[2] ||
	    ar.grid_line[3] != br.grid_line[3] ||
	    a.align_content != b.align_content ||
	    a.align_self != b.align_self ||
	    a.gap != b.gap ||
	    ar.grid_column_count != br.grid_column_count ||
	    ar.grid_row_count != br.grid_row_count ||
	    ar.grid_column_repeat != br.grid_column_repeat ||
	    ar.grid_row_repeat != br.grid_row_repeat) return false;
#if GEA_CSS_GRID
	for (int i = 0; i < kMaxGridTracks; ++i) {
		if (ar.grid_column_type[i] != br.grid_column_type[i] ||
		    ar.grid_row_type[i] != br.grid_row_type[i] ||
		    ar.grid_column_value[i] != br.grid_column_value[i] ||
		    ar.grid_row_value[i] != br.grid_row_value[i]) return false;
	}
#endif
	if (a.width != b.width ||
	    a.height != b.height ||
	    a.width_expression != b.width_expression ||
	    a.height_expression != b.height_expression ||
	    a.width_percent != b.width_percent ||
	    a.height_percent != b.height_percent ||
	    a.min_width != b.min_width ||
	    a.min_height != b.min_height ||
	    a.max_width != b.max_width ||
	    a.max_height != b.max_height ||
	    a.flex != b.flex ||
	    a.flex_shrink != b.flex_shrink ||
	    a.flex_basis != b.flex_basis ||
	    ar.flex_basis_expression != br.flex_basis_expression ||
	    ar.line_height_expression != br.line_height_expression ||
	    a.line_height_multiplier != b.line_height_multiplier) return false;
	if (GEA_CSS_POSITION_PX_0(a) != GEA_CSS_POSITION_PX_0(b) ||
	    GEA_CSS_POSITION_PX_1(a) != GEA_CSS_POSITION_PX_1(b) ||
	    GEA_CSS_POSITION_PX_2(a) != GEA_CSS_POSITION_PX_2(b) ||
	    GEA_CSS_POSITION_PX_3(a) != GEA_CSS_POSITION_PX_3(b) ||
	    GEA_CSS_POSITION_PERCENT_0(a) != GEA_CSS_POSITION_PERCENT_0(b) ||
	    GEA_CSS_POSITION_PERCENT_1(a) != GEA_CSS_POSITION_PERCENT_1(b) ||
	    GEA_CSS_POSITION_PERCENT_2(a) != GEA_CSS_POSITION_PERCENT_2(b) ||
	    GEA_CSS_POSITION_PERCENT_3(a) != GEA_CSS_POSITION_PERCENT_3(b)) return false;
	for (int i = 0; i < 4; ++i) {
		if (
#if GEA_CSS_PADDING
		    a.padding[i] != b.padding[i] ||
#endif
#if GEA_CSS_MARGINS
		    a.margin[i] != b.margin[i] ||
#endif
#if GEA_CSS_BOX_EXPRESSIONS
		    ar.margin_expression[i] != br.margin_expression[i] ||
#endif
#if GEA_CSS_BOX_EXPRESSIONS
		    ar.padding_expression[i] != br.padding_expression[i] ||
#endif
#if GEA_CSS_SIDE_BORDERS
		    ar.border_side_width[i] != br.border_side_width[i] ||
#endif
#if GEA_CSS_BORDER_RELIEF
		    ar.border_relief[i] != br.border_relief[i] ||
#endif
		    a.border_color_flags != b.border_color_flags ||
#if GEA_CSS_SIDE_BORDERS
		    ar.border_side_color[i] != br.border_side_color[i] ||
#endif
#if GEA_CSS_SIDE_BORDERS
		    ar.border_side_alpha[i] != br.border_side_alpha[i] ||
#endif
#if GEA_CSS_PERCENT_RADIUS
		    a.border_radius_percent[GEA_CSS_RADIUS_INDEX(i)] != b.border_radius_percent[GEA_CSS_RADIUS_INDEX(i)] ||
#endif
		    a.border_radius[GEA_CSS_RADIUS_INDEX(i)] != b.border_radius[GEA_CSS_RADIUS_INDEX(i)]) return false;
	}
	if (a.position != b.position ||
	    a.z_index != b.z_index ||
	    a.z_index_auto != b.z_index_auto ||
	    a.bg_color != b.bg_color ||
	    a.has_bg != b.has_bg ||
	    a.bg_alpha != b.bg_alpha ||
	    a.bg_fill != b.bg_fill ||
	    ar.containment != br.containment ||
	    ar.bg_clip != br.bg_clip ||
#if GEA_CSS_BACKGROUND_BLEND
	    ar.bg_blend != br.bg_blend ||
#endif
#if GEA_CSS_BORDER_IMAGE
	    ar.border_image_source != br.border_image_source ||
	    ar.border_image_slice != br.border_image_slice ||
	    ar.border_image_width != br.border_image_width ||
	    ar.border_image_outset != br.border_image_outset ||
	    ar.border_image_repeat != br.border_image_repeat ||
#endif
	    ar.bg_size_list != br.bg_size_list ||
	    ar.bg_position_list != br.bg_position_list ||
	    ar.bg_repeat_list != br.bg_repeat_list ||
	    ar.bg_attachment_list != br.bg_attachment_list ||
	    ar.bg_origin_list != br.bg_origin_list ||
	    ar.bg_gradient_layer != br.bg_gradient_layer || ar.bg_overlay_gradient_layer != br.bg_overlay_gradient_layer || ar.bg_radial_gradient_layer != br.bg_radial_gradient_layer ||
	    ar.bg_image_layer_count != br.bg_image_layer_count ||
	    ar.bg_gradient_from_color != br.bg_gradient_from_color ||
	    ar.bg_gradient_mid_color != br.bg_gradient_mid_color ||
	    ar.bg_gradient_to_color != br.bg_gradient_to_color ||
	    ar.bg_gradient_from_alpha != br.bg_gradient_from_alpha ||
	    ar.bg_gradient_mid_alpha != br.bg_gradient_mid_alpha ||
	    ar.bg_gradient_to_alpha != br.bg_gradient_to_alpha ||
	    ar.bg_gradient_mid_stop != br.bg_gradient_mid_stop ||
	    ar.bg_gradient_to_stop != br.bg_gradient_to_stop ||
	    ar.bg_gradient_has_mid != br.bg_gradient_has_mid ||
	    ar.bg_gradient_angle != br.bg_gradient_angle ||
	    ar.bg_gradient_space != br.bg_gradient_space ||
	    ar.bg_overlay_gradient != br.bg_overlay_gradient ||
	    ar.bg_overlay_gradient_from_color != br.bg_overlay_gradient_from_color ||
	    ar.bg_overlay_gradient_mid_color != br.bg_overlay_gradient_mid_color ||
	    ar.bg_overlay_gradient_to_color != br.bg_overlay_gradient_to_color ||
	    ar.bg_overlay_gradient_from_alpha != br.bg_overlay_gradient_from_alpha ||
	    ar.bg_overlay_gradient_mid_alpha != br.bg_overlay_gradient_mid_alpha ||
	    ar.bg_overlay_gradient_to_alpha != br.bg_overlay_gradient_to_alpha ||
	    ar.bg_overlay_gradient_mid_stop != br.bg_overlay_gradient_mid_stop ||
	    ar.bg_overlay_gradient_to_stop != br.bg_overlay_gradient_to_stop ||
	    ar.bg_overlay_gradient_has_mid != br.bg_overlay_gradient_has_mid ||
	    ar.bg_overlay_gradient_angle != br.bg_overlay_gradient_angle ||
	    ar.bg_overlay_gradient_space != br.bg_overlay_gradient_space ||
	    ar.bg_radial_gradient != br.bg_radial_gradient ||
	    ar.bg_radial_gradient_from_color != br.bg_radial_gradient_from_color ||
	    ar.bg_radial_gradient_to_color != br.bg_radial_gradient_to_color ||
	    ar.bg_radial_gradient_from_alpha != br.bg_radial_gradient_from_alpha ||
	    ar.bg_radial_gradient_to_alpha != br.bg_radial_gradient_to_alpha ||
	    ar.bg_radial_gradient_stop != br.bg_radial_gradient_stop ||
	    ar.bg_radial_gradient_from_stop != br.bg_radial_gradient_from_stop ||
	    ar.bg_radial_gradient_units != br.bg_radial_gradient_units ||
	    ar.bg_radial_gradient_cx != br.bg_radial_gradient_cx ||
	    ar.bg_radial_gradient_cy != br.bg_radial_gradient_cy ||
	    ar.bg_radial_gradient_rx != br.bg_radial_gradient_rx ||
	    ar.bg_radial_gradient_ry != br.bg_radial_gradient_ry ||
	    ar.bg_grid_axes != br.bg_grid_axes ||
	    ar.bg_grid_color != br.bg_grid_color ||
	    ar.bg_grid_alpha != br.bg_grid_alpha ||
	    ar.bg_grid_step_x != br.bg_grid_step_x ||
	    ar.bg_grid_step_y != br.bg_grid_step_y ||
	    ar.bg_grid_line_x != br.bg_grid_line_x ||
	    ar.bg_grid_line_y != br.bg_grid_line_y ||
	    a.active_bg_color != b.active_bg_color ||
	    a.has_active_bg != b.has_active_bg ||
	    a.opacity != b.opacity ||
	    a.blink_interval_ms != b.blink_interval_ms ||
	    a.blink_started_ms != b.blink_started_ms ||
	    a.blink_visible != b.blink_visible ||
	    a.border_width != b.border_width ||
	    a.border_color != b.border_color ||
	    a.border_alpha != b.border_alpha ||
	    ar.transform_preserve_3d != br.transform_preserve_3d ||
	    ar.transform_present != br.transform_present ||
	    ar.translate_present != br.translate_present || ar.rotate_present != br.rotate_present ||
	    ar.scale_present != br.scale_present ||
	    ar.filter_present != br.filter_present ||
	    ar.transform_rotate != br.transform_rotate ||
	    ar.transform_translate_outer_axes != br.transform_translate_outer_axes ||
	    ar.rotate_angle != br.rotate_angle ||
	    ar.rotate_axis_x != br.rotate_axis_x ||
	    ar.rotate_axis_y != br.rotate_axis_y ||
	    ar.rotate_axis_z != br.rotate_axis_z ||
	    ar.scale_x != br.scale_x ||
	    ar.scale_y != br.scale_y ||
	    ar.scale_z != br.scale_z ||
	    ar.transform_rotate_x != br.transform_rotate_x ||
	    ar.transform_rotate_y != br.transform_rotate_y ||
	    ar.translate_x != br.translate_x ||
	    ar.transform_translate_x != br.transform_translate_x ||
	    ar.translate_y != br.translate_y ||
	    ar.transform_translate_y != br.transform_translate_y ||
	    ar.translate_z != br.translate_z ||
	    ar.transform_translate_z != br.transform_translate_z ||
	    ar.translate_x_percent != br.translate_x_percent ||
	    ar.transform_translate_x_percent != br.transform_translate_x_percent ||
	    ar.translate_y_percent != br.translate_y_percent ||
	    ar.transform_translate_y_percent != br.transform_translate_y_percent ||
	    ar.transform_scale_x != br.transform_scale_x ||
	    ar.transform_scale_y != br.transform_scale_y ||
	    ar.transform_scale_z != br.transform_scale_z ||
	    ar.transform_origin_x != br.transform_origin_x ||
	    ar.transform_origin_y != br.transform_origin_y ||
	    ar.perspective != br.perspective ||
	    ar.perspective_origin_x != br.perspective_origin_x ||
	    ar.perspective_origin_y != br.perspective_origin_y ||
	    ar.filter_blur_radius != br.filter_blur_radius ||
	    ar.box_shadow_inset != br.box_shadow_inset ||
	    ar.box_shadow_offset_x != br.box_shadow_offset_x ||
	    ar.box_shadow_offset_y != br.box_shadow_offset_y ||
	    ar.box_shadow_blur_radius != br.box_shadow_blur_radius ||
	    ar.box_shadow_spread != br.box_shadow_spread ||
	    ar.box_shadow_color != br.box_shadow_color ||
	    ar.box_shadow_alpha != br.box_shadow_alpha ||
	    a.font_id != b.font_id ||
	    a.font_size != b.font_size ||
	    a.font_weight != b.font_weight ||
	    a.font_stretch != b.font_stretch ||
	    a.line_height != b.line_height ||
	    a.text_align != b.text_align ||
	    a.text_align_last != b.text_align_last ||
	    a.text_wrap_style != b.text_wrap_style ||
#if GEA_CSS_TEXT_EMPHASIS
	    a.text_emphasis != b.text_emphasis ||
	    a.text_emphasis_color != b.text_emphasis_color ||
#endif
#if GEA_CSS_TEXT_FILL_COLOR
	    a.text_fill_set != b.text_fill_set || a.text_fill_color != b.text_fill_color || a.text_fill_alpha != b.text_fill_alpha ||
#endif
	    a.vertical_align != b.vertical_align ||
	    a.overflow != b.overflow ||
	    a.overflow_x != b.overflow_x ||
	    a.overflow_y != b.overflow_y ||
	    a.mask_right_fade_width != b.mask_right_fade_width ||
	    a.image_fit != b.image_fit ||
	    a.backface_hidden != b.backface_hidden ||
	    a.text_decoration != b.text_decoration ||
	    a.text_transform != b.text_transform ||
	    a.letter_spacing != b.letter_spacing ||
	    a.white_space != b.white_space ||
	    a.text_overflow != b.text_overflow) return false;
	return true;
}

bool styleEqualExceptLocalDisplayCommands(const ComputedStyle &a, const ComputedStyle &b)
{
	const RareStyle &ar = rstyle(a);
	const RareStyle &br = rstyle(b);
	if (ar.transform_present != br.transform_present || ar.translate_present != br.translate_present || ar.rotate_present != br.rotate_present ||
	    ar.scale_present != br.scale_present || ar.filter_present != br.filter_present) return false;
	if (a.visibility != b.visibility || a.display != b.display ||
	    a.flex_direction != b.flex_direction ||
	    a.flex_direction_explicit != b.flex_direction_explicit ||
	    a.display_explicit != b.display_explicit ||
	    a.box_sizing != b.box_sizing ||
	    a.float_side != b.float_side ||
	    a.clear_side != b.clear_side ||
	    ar.margin_trim != br.margin_trim ||
	    a.table_part != b.table_part || ar.table_role != br.table_role || ar.border_collapse != br.border_collapse ||
	    ar.border_spacing_x != br.border_spacing_x || ar.border_spacing_y != br.border_spacing_y ||
	    ar.max_lines != br.max_lines ||
	    ar.line_clamp_flags != br.line_clamp_flags ||
	    ar.block_ellipsis != br.block_ellipsis ||
	    ar.column_count != br.column_count ||
	    ar.column_width != br.column_width ||
	    a.writing_mode != b.writing_mode ||
	    a.direction != b.direction ||
	    a.row_gap != b.row_gap ||
	    a.column_gap != b.column_gap ||
	    a.row_gap_percent != b.row_gap_percent ||
	    a.column_gap_percent != b.column_gap_percent ||
	    a.margin_auto != b.margin_auto ||
	    a.order != b.order ||
	    a.flex_wrap != b.flex_wrap ||
	    a.justify_content != b.justify_content ||
	    a.align_items != b.align_items ||
	    a.justify_items != b.justify_items ||
	    ar.aspect_ratio != br.aspect_ratio ||
	    ar.flex_line_count != br.flex_line_count ||
	    ar.justify_self != br.justify_self ||
	    ar.grid_line[0] != br.grid_line[0] ||
	    ar.grid_line[1] != br.grid_line[1] ||
	    ar.grid_line[2] != br.grid_line[2] ||
	    ar.grid_line[3] != br.grid_line[3] ||
	    a.align_content != b.align_content ||
	    a.align_self != b.align_self ||
	    a.gap != b.gap ||
	    ar.grid_column_count != br.grid_column_count ||
	    ar.grid_row_count != br.grid_row_count ||
	    ar.grid_column_repeat != br.grid_column_repeat ||
	    ar.grid_row_repeat != br.grid_row_repeat) return false;
#if GEA_CSS_GRID
	for (int i = 0; i < kMaxGridTracks; ++i) {
		if (ar.grid_column_type[i] != br.grid_column_type[i] ||
		    ar.grid_row_type[i] != br.grid_row_type[i] ||
		    ar.grid_column_value[i] != br.grid_column_value[i] ||
		    ar.grid_row_value[i] != br.grid_row_value[i]) return false;
	}
#endif
	if (a.width != b.width ||
	    a.height != b.height ||
	    a.width_expression != b.width_expression ||
	    a.height_expression != b.height_expression ||
	    a.width_percent != b.width_percent ||
	    a.height_percent != b.height_percent ||
	    a.min_width != b.min_width ||
	    a.min_height != b.min_height ||
	    a.max_width != b.max_width ||
	    a.max_height != b.max_height ||
	    a.flex != b.flex ||
	    a.flex_shrink != b.flex_shrink ||
	    a.flex_basis != b.flex_basis ||
	    ar.flex_basis_expression != br.flex_basis_expression ||
	    ar.line_height_expression != br.line_height_expression ||
	    a.line_height_multiplier != b.line_height_multiplier) return false;
	if (GEA_CSS_POSITION_PX_0(a) != GEA_CSS_POSITION_PX_0(b) ||
	    GEA_CSS_POSITION_PX_1(a) != GEA_CSS_POSITION_PX_1(b) ||
	    GEA_CSS_POSITION_PX_2(a) != GEA_CSS_POSITION_PX_2(b) ||
	    GEA_CSS_POSITION_PX_3(a) != GEA_CSS_POSITION_PX_3(b) ||
	    GEA_CSS_POSITION_PERCENT_0(a) != GEA_CSS_POSITION_PERCENT_0(b) ||
	    GEA_CSS_POSITION_PERCENT_1(a) != GEA_CSS_POSITION_PERCENT_1(b) ||
	    GEA_CSS_POSITION_PERCENT_2(a) != GEA_CSS_POSITION_PERCENT_2(b) ||
	    GEA_CSS_POSITION_PERCENT_3(a) != GEA_CSS_POSITION_PERCENT_3(b)) return false;
	for (int i = 0; i < 4; ++i) {
		if (boxInset(a, i) != boxInset(b, i) ||
#if GEA_CSS_PADDING
		    a.padding[i] != b.padding[i] ||
#endif
#if GEA_CSS_MARGINS
		    a.margin[i] != b.margin[i] ||
#endif
#if GEA_CSS_BOX_EXPRESSIONS
		    ar.margin_expression[i] != br.margin_expression[i] ||
#endif
#if GEA_CSS_BOX_EXPRESSIONS
		    ar.padding_expression[i] != br.padding_expression[i] ||
#endif
		    false) return false;
	}
	if (a.position != b.position ||
	    a.z_index != b.z_index ||
	    a.z_index_auto != b.z_index_auto ||
	    a.opacity != b.opacity ||
	    a.blink_interval_ms != b.blink_interval_ms ||
	    a.blink_started_ms != b.blink_started_ms ||
	    a.blink_visible != b.blink_visible ||
	    ar.filter_blur_radius != br.filter_blur_radius ||
	    ar.box_shadow_inset != br.box_shadow_inset ||
	    ar.box_shadow_offset_x != br.box_shadow_offset_x ||
	    ar.box_shadow_offset_y != br.box_shadow_offset_y ||
	    ar.box_shadow_blur_radius != br.box_shadow_blur_radius ||
	    ar.box_shadow_spread != br.box_shadow_spread ||
	    ar.box_shadow_color != br.box_shadow_color ||
	    ar.box_shadow_alpha != br.box_shadow_alpha ||
	    a.font_id != b.font_id ||
	    a.font_size != b.font_size ||
	    a.font_weight != b.font_weight ||
	    a.font_stretch != b.font_stretch ||
	    a.line_height != b.line_height ||
	    a.text_align != b.text_align ||
	    a.text_align_last != b.text_align_last ||
	    a.text_wrap_style != b.text_wrap_style ||
#if GEA_CSS_TEXT_EMPHASIS
	    a.text_emphasis != b.text_emphasis ||
	    a.text_emphasis_color != b.text_emphasis_color ||
#endif
#if GEA_CSS_TEXT_FILL_COLOR
	    a.text_fill_set != b.text_fill_set || a.text_fill_color != b.text_fill_color || a.text_fill_alpha != b.text_fill_alpha ||
#endif
	    a.vertical_align != b.vertical_align ||
	    a.overflow != b.overflow ||
	    a.overflow_x != b.overflow_x ||
	    a.overflow_y != b.overflow_y ||
	    a.mask_right_fade_width != b.mask_right_fade_width ||
	    a.image_fit != b.image_fit ||
	    a.text_decoration != b.text_decoration ||
	    a.text_transform != b.text_transform ||
	    a.letter_spacing != b.letter_spacing ||
	    a.white_space != b.white_space ||
	    a.text_overflow != b.text_overflow) return false;
	return true;
}

bool styleExactlyEqual(const ComputedStyle &a, const ComputedStyle &b)
{
	return a.text_color == b.text_color &&
	       a.text_alpha == b.text_alpha &&
	       styleEqualExceptTextPaint(a, b);
}

bool isPlainOpaqueBackground(const ComputedStyle &style)
{
	const RareStyle &rs = rstyle(style);
	return style.has_bg &&
	       style.bg_alpha == 255 &&
	       style.bg_fill == 0 &&
	       rs.bg_gradient_has_mid == 0 &&
	       rs.bg_overlay_gradient == 0 &&
	       rs.bg_radial_gradient == 0 &&
	       rs.bg_grid_axes == 0;
}

bool styleEqualExceptPlainBackgroundColor(const ComputedStyle &a, const ComputedStyle &b)
{
	if (a.bg_color == b.bg_color) return false;
	if (!isPlainOpaqueBackground(a) || !isPlainOpaqueBackground(b)) return false;
	ComputedStyle patched = b;
	patched.bg_color = a.bg_color;
	return styleExactlyEqual(a, patched);
}

void markClassRecomputeStyleDiff(int node, const ComputedStyle &beforeStyle, int beforeImageId, bool firstLineChanged)
{
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return;
	Node &target = state.nodes[node];
	if (beforeImageId == target.image_id && styleExactlyEqual(beforeStyle, target.computedStyle()) && !firstLineChanged) return;
	if (!nodeParticipatesInMountedTree(state, node)) return;
#if GEA_UI_SVG
	// A shape's style only feeds its svg's scene: repaint that svg alone.
	if (svg::isShape(node)) {
		svg::noteNodeChanged(node);
		return;
	}
#endif
	const bool hadRecolor = target.render.bg_recolor_pending;
	const bool canRecolor = !target.render.dirty || hadRecolor;
	target.render.text_partial_dirty = 0;
	target.render.bg_recolor_pending = 0;
	if (firstLineChanged) {
		target.render.dirty = 1;
		target.render.layout_dirty = 1;
#if GEA_CSS_SCROLLING
		target.render.non_scroll_dirty = 1;
#endif
		Tree::instance().markNodeDisplayCommandsDirty(node);
		// First-line backgrounds are recorded with descendant text fragments.
		// Rebuilding only the owner's box would retain their old fill commands.
		auto invalidateText = [&](auto &&self, int parent) -> void {
			for (int child = state.nodes[parent].first_child; child >= 0; child = state.nodes[child].next_sibling) {
				if (state.nodes[child].type == NodeType::Text) {
					state.nodes[child].render.dirty = 1;
#if GEA_CSS_SCROLLING
					state.nodes[child].render.non_scroll_dirty = 1;
#endif
					Tree::instance().markNodeDisplayCommandsDirty(child);
				}
				self(self, child);
			}
		};
		invalidateText(invalidateText, node);
	}
	if (beforeImageId == target.image_id && styleExactlyEqual(beforeStyle, target.computedStyle()) && firstLineChanged) {
		return;
	}

	// Gaining or losing a background or border decides whether an inline <span> is a box or a transparent run
	// in its paragraph's line boxes, so that change is geometry, not paint -- even though the colour alone is.
	const bool boxPaintFlipped =
	    (beforeStyle.has_bg || hasAnyBorder(beforeStyle)) != (target.computedStyle().has_bg || hasAnyBorder(target.computedStyle()));
	if (boxPaintFlipped) {
		target.render.dirty = 1;
#if GEA_CSS_SCROLLING
		target.render.non_scroll_dirty = 1;
#endif
		target.render.layout_dirty = 1;
		Tree::instance().markDisplayListDirty();
		return;
	}

	if (beforeImageId == target.image_id && styleEqualExceptTextPaint(beforeStyle, target.computedStyle())) {
		if (target.type == NodeType::Text || borderUsesCurrentColor(target.computedStyle()) || borderUsesCurrentColor(beforeStyle)) {
			target.render.dirty = 1;  // paint-only: text color; geometry untouched
#if GEA_CSS_SCROLLING
			target.render.non_scroll_dirty = 1;
#endif
			Tree::instance().markNodeDisplayCommandsDirty(node);
		}
		return;
	}

	if (beforeImageId == target.image_id && styleEqualExceptPlainBackgroundColor(beforeStyle, target.computedStyle())) {
		// Preserve `bg_recolor_from` across coalesced changes. The in-place recolor
		// rewrites framebuffer pixels equal to `from`. If several background-color
		// changes land between renders (e.g. fast rotary spins A->B->C), overwriting
		// `from` each time leaves it at an intermediate color (B/C) while the framebuffer
		// is still the original (A) from the last render — so almost nothing matches and
		// the background only partially recolors, leaving a patchwork that never
		// converges. Capture `from` only on the first change since the last render (when
		// the framebuffer still matches the current style), and read the destination from the current style.
		if (canRecolor && !firstLineChanged) {
			if (!hadRecolor) target.render.bg_recolor_from = beforeStyle.bg_color;
			target.render.bg_recolor_pending = 1;
		}
		target.render.dirty = 1;  // paint-only: background recolor; geometry untouched
#if GEA_CSS_SCROLLING
		target.render.non_scroll_dirty = 1;
#endif
		Tree::instance().markNodeDisplayCommandsDirty(node);
		return;
	}

	target.render.dirty = 1;
#if GEA_CSS_SCROLLING
	target.render.non_scroll_dirty = 1;
#endif
	if (preserves3D(beforeStyle) != preserves3D(target.computedStyle()))
		Tree::instance().markDisplayListDirty();
	if (beforeImageId == target.image_id && styleEqualExceptLocalDisplayCommands(beforeStyle, target.computedStyle())) {
		// Local display-command diff: geometry equal by the predicate's
		// construction (transforms ride transform_dirty), so no layout pass.
		const RareStyle &beforeRare = rstyle(beforeStyle);
		const RareStyle &targetRare = rstyle(target.computedStyle());
		if (beforeRare.transform_rotate != targetRare.transform_rotate ||
		    beforeRare.transform_translate_outer_axes != targetRare.transform_translate_outer_axes ||
		    beforeRare.rotate_angle != targetRare.rotate_angle ||
		    beforeRare.rotate_axis_x != targetRare.rotate_axis_x ||
		    beforeRare.rotate_axis_y != targetRare.rotate_axis_y ||
		    beforeRare.rotate_axis_z != targetRare.rotate_axis_z ||
		    beforeRare.scale_x != targetRare.scale_x ||
		    beforeRare.scale_y != targetRare.scale_y ||
		    beforeRare.scale_z != targetRare.scale_z ||
		    beforeRare.transform_rotate_x != targetRare.transform_rotate_x ||
		    beforeRare.transform_rotate_y != targetRare.transform_rotate_y ||
		    beforeRare.translate_x != targetRare.translate_x ||
		    beforeRare.transform_translate_x != targetRare.transform_translate_x ||
		    beforeRare.translate_y != targetRare.translate_y ||
		    beforeRare.transform_translate_y != targetRare.transform_translate_y ||
		    beforeRare.translate_z != targetRare.translate_z ||
		    beforeRare.transform_translate_z != targetRare.transform_translate_z ||
		    beforeRare.translate_x_percent != targetRare.translate_x_percent ||
		    beforeRare.transform_translate_x_percent != targetRare.transform_translate_x_percent ||
		    beforeRare.translate_y_percent != targetRare.translate_y_percent ||
		    beforeRare.transform_translate_y_percent != targetRare.transform_translate_y_percent ||
		    beforeRare.transform_scale_x != targetRare.transform_scale_x ||
		    beforeRare.transform_scale_y != targetRare.transform_scale_y ||
		    beforeRare.transform_scale_z != targetRare.transform_scale_z ||
		    beforeRare.transform_origin_x != targetRare.transform_origin_x ||
		    beforeRare.transform_origin_y != targetRare.transform_origin_y ||
		    beforeRare.perspective != targetRare.perspective ||
		    beforeRare.perspective_origin_x != targetRare.perspective_origin_x ||
		    beforeRare.perspective_origin_y != targetRare.perspective_origin_y) {
#if GEA_CSS_TRANSFORMS
			target.render.transform_dirty = 1;
#endif
			if (state.fixedPositionUsed) target.render.layout_dirty = 1;

#if GEA_CSS_TRANSFORMS
			state.transformScanSerial = ~0ull;
			state.transformScanValid = false;  // a transform was added/changed → drop durable no-transform cache
#endif
		}
		Tree::instance().markNodeDisplayCommandsDirty(node);
		// Flattened backface visibility changes the whole descendant paint group.
		if (beforeStyle.backface_hidden != target.computedStyle().backface_hidden ||
		    rstyle(beforeStyle).transform_preserve_3d != rstyle(target.computedStyle()).transform_preserve_3d)
			Tree::instance().markDisplayListDirty();
		return;
	}
	// Class-driven size/position changes owe the same out-of-flow leaf
	// locality as individual Width/Height/Top/Left setters. A selected
	// pagination dot cannot move siblings or change draw order.
	if (beforeImageId == target.image_id && target.first_child < 0 && target.type != NodeType::Text &&
	    beforeStyle.position == 1 && target.computedStyle().position == 1 && !firstLineChanged &&
	    target.computedStyle().mask_right_fade_width == 0 && rstyle(target.computedStyle()).filter_blur_radius == 0 &&
	    rstyle(target.computedStyle()).box_shadow_alpha == 0 &&
	    !rstyle(beforeStyle).transform_present && !rstyle(target.computedStyle()).transform_present &&
	    !rstyle(beforeStyle).translate_present && !rstyle(target.computedStyle()).translate_present &&
	    !rstyle(beforeStyle).rotate_present && !rstyle(target.computedStyle()).rotate_present &&
	    !rstyle(beforeStyle).scale_present && !rstyle(target.computedStyle()).scale_present) {
		ComputedStyle geometryNormalized = target.computedStyle();
		geometryNormalized.width = beforeStyle.width;
		geometryNormalized.height = beforeStyle.height;
#if GEA_CSS_POSITION_TOP
		GEA_CSS_POSITION_PX_0(geometryNormalized) = GEA_CSS_POSITION_PX_0(beforeStyle);
#endif
#if GEA_CSS_POSITION_RIGHT
		GEA_CSS_POSITION_PX_1(geometryNormalized) = GEA_CSS_POSITION_PX_1(beforeStyle);
#endif
#if GEA_CSS_POSITION_BOTTOM
		GEA_CSS_POSITION_PX_2(geometryNormalized) = GEA_CSS_POSITION_PX_2(beforeStyle);
#endif
#if GEA_CSS_POSITION_LEFT
		GEA_CSS_POSITION_PX_3(geometryNormalized) = GEA_CSS_POSITION_PX_3(beforeStyle);
#endif
		if (styleEqualExceptLocalDisplayCommands(beforeStyle, geometryNormalized)) {
			target.render.layout_dirty = 1;
			Tree::instance().markNodeDisplayCommandsDirty(node);
			return;
		}
	}
	target.render.layout_dirty = 1;
	Tree::instance().markDisplayListDirty();
}

struct CssText {
	const char *data = "";
	std::uint16_t length = 0;
	bool owned = false;
	bool hasVar = false;
	bool trimClean = true;

	CssText() = default;

	~CssText()
	{
		reset();
	}

	CssText(const CssText &other)
	{
		assign(other.data, other.length, other.owned);
	}

	CssText &operator=(const CssText &other)
	{
		if (this == &other) return *this;
		reset();
		assign(other.data, other.length, other.owned);
		return *this;
	}

	CssText(CssText &&other) noexcept
	    : data(other.data),
	      length(other.length),
	      owned(other.owned),
	      hasVar(other.hasVar),
	      trimClean(other.trimClean)
	{
		other.data = "";
		other.length = 0;
		other.owned = false;
		other.hasVar = false;
		other.trimClean = true;
	}

	CssText &operator=(CssText &&other) noexcept
	{
		if (this == &other) return *this;
		reset();
		data = other.data;
		length = other.length;
		owned = other.owned;
		hasVar = other.hasVar;
		trimClean = other.trimClean;
		other.data = "";
		other.length = 0;
		other.owned = false;
		other.hasVar = false;
		other.trimClean = true;
		return *this;
	}

	static CssText literal(const char *text)
	{
		CssText out;
		out.data = text ? text : "";
		out.length = clampLength(std::strlen(out.data));
		out.owned = false;
		out.refreshFlags();
		return out;
	}

	static CssText copy(const std::string &text)
	{
		CssText out;
		out.assignCopy(text.c_str(), text.size());
		return out;
	}

	static CssText view(const std::string &text)
	{
		CssText out;
		out.data = text.c_str();
		out.length = clampLength(text.size());
		out.owned = false;
		out.refreshFlags();
		return out;
	}

	static CssText view(const char *text, std::size_t size)
	{
		CssText out;
		out.data = text ? text : "";
		out.length = clampLength(size);
		out.owned = false;
		out.refreshFlags();
		return out;
	}

	bool empty() const { return length == 0; }
	const char *c_str() const { return data ? data : ""; }
	std::string str() const { return std::string(c_str(), length); }
	bool hasVarReference() const { return hasVar; }

	bool equals(const char *text) const
	{
		const char *rhs = text ? text : "";
		const std::size_t rhsLen = std::strlen(rhs);
		return rhsLen == length && std::memcmp(c_str(), rhs, length) == 0;
	}

	bool contains(const char *needle) const
	{
		return needle && std::strstr(c_str(), needle) != nullptr;
	}

	bool startsWith(const char *prefix) const
	{
		if (!prefix) return false;
		const std::size_t prefixLen = std::strlen(prefix);
		return prefixLen <= length && std::memcmp(c_str(), prefix, prefixLen) == 0;
	}

	std::string trimmedStr() const
	{
		if (trimClean) return str();
		std::size_t b = 0;
		std::size_t e = length;
		const char *text = c_str();
		while (b < e && static_cast<unsigned char>(text[b]) <= ' ') ++b;
		while (e > b && static_cast<unsigned char>(text[e - 1]) <= ' ') --e;
		return std::string(text + b, e - b);
	}

private:
	static std::uint16_t clampLength(std::size_t size)
	{
		return size > 0xFFFFu ? static_cast<std::uint16_t>(0xFFFFu) : static_cast<std::uint16_t>(size);
	}

	void reset()
	{
		if (owned) delete[] const_cast<char *>(data);
		data = "";
		length = 0;
		owned = false;
		hasVar = false;
		trimClean = true;
	}

	void assign(const char *text, std::uint16_t size, bool copyText)
	{
		if (copyText)
			assignCopy(text, size);
		else {
			data = text ? text : "";
			length = size;
			owned = false;
			refreshFlags();
		}
	}

	void assignCopy(const char *text, std::size_t size)
	{
		length = clampLength(size);
		char *copy = new char[static_cast<std::size_t>(length) + 1];
		if (length > 0 && text) std::memcpy(copy, text, length);
		copy[length] = '\0';
		data = copy;
		owned = true;
		refreshFlags();
	}

	void refreshFlags()
	{
		const char *text = c_str();
		hasVar = false;
		for (std::uint16_t i = 0; i + 4 <= length; ++i) {
			if (std::memcmp(text + i, "var(", 4) == 0) {
				hasVar = true;
				break;
			}
		}
		trimClean = length == 0 ||
		            (static_cast<unsigned char>(text[0]) > ' ' &&
		             static_cast<unsigned char>(text[length - 1]) > ' ');
	}
};

CssAtomId atomForText(const CssText &text)
{
	return text.empty() ? kInvalidCssAtom : internCssAtom(text.c_str(), text.length);
}

enum class CssRuleProperty : std::uint8_t {
	Other,
	Custom,
	Animation
};

using CssDeclarationId = StyleDeclaration;

// CSS Logical Properties 4, resolved for horizontal-tb ltr: the inline axis is
// horizontal and starts on the left. Other writing modes and rtl still map this
// way. A logical longhand classifies as its physical property.
const char *physicalLogicalLonghand(const char *property)
{
	static const std::pair<const char *, const char *> longhands[] = {
		{"inline-size", "width"},
		{"block-size", "height"},
		{"min-inline-size", "min-width"},
		{"min-block-size", "min-height"},
		{"max-inline-size", "max-width"},
		{"max-block-size", "max-height"},
		{"margin-inline-start", "margin-left"},
		{"margin-inline-end", "margin-right"},
		{"margin-block-start", "margin-top"},
		{"margin-block-end", "margin-bottom"},
		{"padding-inline-start", "padding-left"},
		{"padding-inline-end", "padding-right"},
		{"padding-block-start", "padding-top"},
		{"padding-block-end", "padding-bottom"},
		{"inset-inline-start", "left"},
		{"inset-inline-end", "right"},
		{"inset-block-start", "top"},
		{"inset-block-end", "bottom"},
		{"border-inline-start", "border-left"},
		{"border-inline-end", "border-right"},
		{"border-block-start", "border-top"},
		{"border-block-end", "border-bottom"},
		{"border-inline-start-width", "border-left-width"},
		{"border-inline-start-color", "border-left-color"},
		{"border-inline-start-style", "border-left-style"},
		{"border-inline-end-width", "border-right-width"},
		{"border-inline-end-color", "border-right-color"},
		{"border-inline-end-style", "border-right-style"},
		{"border-block-start-width", "border-top-width"},
		{"border-block-start-color", "border-top-color"},
		{"border-block-start-style", "border-top-style"},
		{"border-block-end-width", "border-bottom-width"},
		{"border-block-end-color", "border-bottom-color"},
		{"border-block-end-style", "border-bottom-style"},
		{"border-start-start-radius", "border-top-left-radius"},
		{"border-start-end-radius", "border-top-right-radius"},
		{"border-end-start-radius", "border-bottom-left-radius"},
		{"border-end-end-radius", "border-bottom-right-radius"}
	};
	for (const auto &entry : longhands)
		if (std::strcmp(property, entry.first) == 0) return entry.second;
	return nullptr;
}

// A logical shorthand for two physical sides: `split` values give the second
// side its own value (one value sets both); otherwise both take the value.
struct LogicalPair {
	const char *name;
	StyleDeclaration declaration;
	StyleDeclaration first, second;
	bool split;
};

const LogicalPair *logicalPairFor(const char *property, StyleDeclaration declaration = StyleDeclaration::Unknown)
{
	static const LogicalPair pairs[] = {
		{"margin-inline", StyleDeclaration::MarginInline, StyleDeclaration::MarginLeft, StyleDeclaration::MarginRight, true},
		{"margin-block", StyleDeclaration::MarginBlock, StyleDeclaration::MarginTop, StyleDeclaration::MarginBottom, true},
		{"padding-inline", StyleDeclaration::PaddingInline, StyleDeclaration::PaddingLeft, StyleDeclaration::PaddingRight, true},
		{"padding-block", StyleDeclaration::PaddingBlock, StyleDeclaration::PaddingTop, StyleDeclaration::PaddingBottom, true},
		{"inset-inline", StyleDeclaration::InsetInline, StyleDeclaration::Left, StyleDeclaration::Right, true},
		{"inset-block", StyleDeclaration::InsetBlock, StyleDeclaration::Top, StyleDeclaration::Bottom, true},
		{"border-inline", StyleDeclaration::BorderInline, StyleDeclaration::BorderLeft, StyleDeclaration::BorderRight, false},
		{"border-block", StyleDeclaration::BorderBlock, StyleDeclaration::BorderTop, StyleDeclaration::BorderBottom, false},
		{"border-inline-width", StyleDeclaration::BorderInlineWidth, StyleDeclaration::BorderLeftWidth, StyleDeclaration::BorderRightWidth, true},
		{"border-block-width", StyleDeclaration::BorderBlockWidth, StyleDeclaration::BorderTopWidth, StyleDeclaration::BorderBottomWidth, true},
		{"border-inline-color", StyleDeclaration::BorderInlineColor, StyleDeclaration::BorderLeftColor, StyleDeclaration::BorderRightColor, true},
		{"border-block-color", StyleDeclaration::BorderBlockColor, StyleDeclaration::BorderTopColor, StyleDeclaration::BorderBottomColor, true},
		{"border-inline-style", StyleDeclaration::BorderInlineStyle, StyleDeclaration::BorderLeftStyle, StyleDeclaration::BorderRightStyle, true},
		{"border-block-style", StyleDeclaration::BorderBlockStyle, StyleDeclaration::BorderTopStyle, StyleDeclaration::BorderBottomStyle, true}
	};
	for (const auto &pair : pairs)
		if (property ? std::strcmp(property, pair.name) == 0 : pair.declaration == declaration) return &pair;
	return nullptr;
}

// CSS Logical 4, 2: the physical property a flow-relative one maps to with the
// element's own writing mode and direction. `declaration` is its horizontal-tb
// ltr mapping (physicalLogicalLonghand, LogicalPair), which a document
// without vertical or right-to-left content keeps. Those inherit from the
// ancestors the cascade already resolved.
CssDeclarationId flowRelativeDeclaration(int nodeId, CssDeclarationId declaration)
{
	const TreeState &state = treeState();
	if ((!state.verticalWritingSeen && !state.rtlSeen) || nodeId < 0 || nodeId >= state.nodeCount) return declaration;
	int mode = -1, direction = -1;
	for (int id = nodeId; id >= 0 && (mode < 0 || direction < 0); id = state.nodes[id].parent) {
		const ComputedStyle &style = state.nodes[id].computedStyle();
		if (mode < 0) mode = style.writing_mode;
		if (direction < 0) direction = style.direction;
	}
	const bool vertical = mode > 0, rtl = direction == 1;
	if (!vertical && !rtl) return declaration;
	if (vertical) {
		static constexpr CssDeclarationId sizes[][2] = {
			{CssDeclarationId::Width, CssDeclarationId::Height},
			{CssDeclarationId::MinWidth, CssDeclarationId::MinHeight},
			{CssDeclarationId::MaxWidth, CssDeclarationId::MaxHeight}};
		for (const auto &size : sizes) {
			if (declaration == size[0]) return size[1];
			if (declaration == size[1]) return size[0];
		}
	}
	// Sides in top, right, bottom, left order: block-start, inline-end,
	// block-end and inline-start in the horizontal-tb ltr mapping. The block
	// axis starts on the left in vertical-lr and sideways-lr and on the right
	// in vertical-rl and sideways-rl; lines run down, but up in sideways-lr.
	const int blockStart = mode == 0 ? 0 : mode == 1 || mode == 4 ? 3 : 1;
	const int inlineStart = ((mode == 0 ? 3 : mode == 4 ? 2 : 0) + (rtl ? 2 : 0)) % 4;
	const int physical[4] = {blockStart, (inlineStart + 2) % 4, (blockStart + 2) % 4, inlineStart};
	static constexpr CssDeclarationId sides[] = {
		CssDeclarationId::MarginTop, CssDeclarationId::PaddingTop, CssDeclarationId::Top, CssDeclarationId::BorderTop,
		CssDeclarationId::BorderTopWidth, CssDeclarationId::BorderTopColor, CssDeclarationId::BorderTopStyle};
	for (const CssDeclarationId first : sides) {
		const int side = static_cast<int>(declaration) - static_cast<int>(first);
		if (side >= 0 && side < 4) return static_cast<CssDeclarationId>(static_cast<int>(first) + physical[side]);
	}
	return declaration;
}

CssDeclarationId classifyDeclaration(const char *property)
{
	if (!property || !*property) return CssDeclarationId::Unknown;
	// Position updates are frequent; resolve them before the long declaration list.
	if (std::strcmp(property, "top") == 0) return CssDeclarationId::Top;
	if (std::strcmp(property, "left") == 0) return CssDeclarationId::Left;
	if (std::strcmp(property, "right") == 0) return CssDeclarationId::Right;
	if (std::strcmp(property, "bottom") == 0) return CssDeclarationId::Bottom;
	if (property[0] == '-' && property[1] == '-') return CssDeclarationId::Custom;
	if (std::strstr(property, "inline") || std::strstr(property, "block") || std::strstr(property, "start") || std::strstr(property, "end")) {
		if (const char *physical = physicalLogicalLonghand(property)) return classifyDeclaration(physical);
		if (const LogicalPair *pair = logicalPairFor(property)) return pair->declaration;
	}
	if (std::strcmp(property, "color-scheme") == 0 ||
		    std::strcmp(property, "isolation") == 0 ||
	    std::strcmp(property, "outline") == 0 ||
	    std::strcmp(property, "scroll-snap-align") == 0 ||
	    std::strcmp(property, "scroll-snap-type") == 0 ||
	    std::strcmp(property, "scrollbar-width") == 0 ||
	    std::strcmp(property, "text-shadow") == 0 ||
	    std::strcmp(property, "cursor") == 0 ||
	    std::strcmp(property, "-webkit-tap-highlight-color") == 0)
		return CssDeclarationId::Ignored;
	if (std::strcmp(property, "animation") == 0) return CssDeclarationId::Animation;
	if (std::strcmp(property, "transition") == 0) return CssDeclarationId::Transition;
	if (std::strcmp(property, "animation-play-state") == 0) return CssDeclarationId::AnimationPlayState;
	if (std::strcmp(property, "font") == 0) return CssDeclarationId::Font;
	if (std::strcmp(property, "display") == 0) return CssDeclarationId::Display;
	if (std::strcmp(property, "flex-direction") == 0) return CssDeclarationId::FlexDirection;
	if (std::strcmp(property, "flex-wrap") == 0) return CssDeclarationId::FlexWrap;
	if (std::strcmp(property, "flex-line-count") == 0) return CssDeclarationId::FlexLineCount;
	if (std::strcmp(property, "justify-content") == 0) return CssDeclarationId::JustifyContent;
	if (std::strcmp(property, "align-items") == 0) return CssDeclarationId::AlignItems;
	if (std::strcmp(property, "justify-items") == 0) return CssDeclarationId::JustifyItems;
	if (std::strcmp(property, "justify-self") == 0) return CssDeclarationId::JustifySelf;
	if (std::strcmp(property, "grid-row-start") == 0) return CssDeclarationId::GridRowStart;
	if (std::strcmp(property, "grid-column-start") == 0) return CssDeclarationId::GridColumnStart;
	if (std::strcmp(property, "grid-row-end") == 0) return CssDeclarationId::GridRowEnd;
	if (std::strcmp(property, "grid-column-end") == 0) return CssDeclarationId::GridColumnEnd;
	if (std::strcmp(property, "grid-row") == 0) return CssDeclarationId::GridRow;
	if (std::strcmp(property, "grid-column") == 0) return CssDeclarationId::GridColumn;
	if (std::strcmp(property, "grid-area") == 0) return CssDeclarationId::GridArea;
	if (std::strcmp(property, "grid-template") == 0) return CssDeclarationId::GridTemplate;
	if (std::strcmp(property, "grid") == 0) return CssDeclarationId::Grid;
	if (std::strcmp(property, "align-content") == 0) return CssDeclarationId::AlignContent;
	if (std::strcmp(property, "align-self") == 0) return CssDeclarationId::AlignSelf;
	if (std::strcmp(property, "place-items") == 0) return CssDeclarationId::PlaceItems;
	if (std::strcmp(property, "place-content") == 0) return CssDeclarationId::PlaceContent;
	if (std::strcmp(property, "place-self") == 0) return CssDeclarationId::PlaceSelf;
	if (std::strcmp(property, "grid-template-columns") == 0) return CssDeclarationId::GridTemplateColumns;
	if (std::strcmp(property, "grid-template-rows") == 0) return CssDeclarationId::GridTemplateRows;
	if (std::strcmp(property, "content") == 0) return CssDeclarationId::Content;
	if (std::strcmp(property, "gap") == 0) return CssDeclarationId::Gap;
	if (std::strcmp(property, "width") == 0) return CssDeclarationId::Width;
	if (std::strcmp(property, "height") == 0) return CssDeclarationId::Height;
	if (std::strcmp(property, "min-width") == 0) return CssDeclarationId::MinWidth;
	if (std::strcmp(property, "min-height") == 0) return CssDeclarationId::MinHeight;
	if (std::strcmp(property, "max-width") == 0) return CssDeclarationId::MaxWidth;
	if (std::strcmp(property, "max-height") == 0) return CssDeclarationId::MaxHeight;
	if (std::strcmp(property, "flex") == 0) return CssDeclarationId::Flex;
	if (std::strcmp(property, "flex-grow") == 0) return CssDeclarationId::FlexGrow;
	if (std::strcmp(property, "flex-shrink") == 0) return CssDeclarationId::FlexShrink;
	if (std::strcmp(property, "flex-basis") == 0) return CssDeclarationId::FlexBasis;
	if (std::strcmp(property, "padding") == 0) return CssDeclarationId::Padding;
	if (std::strcmp(property, "padding-top") == 0) return CssDeclarationId::PaddingTop;
	if (std::strcmp(property, "padding-right") == 0) return CssDeclarationId::PaddingRight;
	if (std::strcmp(property, "padding-bottom") == 0) return CssDeclarationId::PaddingBottom;
	if (std::strcmp(property, "padding-left") == 0) return CssDeclarationId::PaddingLeft;
	if (std::strcmp(property, "margin") == 0) return CssDeclarationId::Margin;
	if (std::strcmp(property, "margin-top") == 0) return CssDeclarationId::MarginTop;
	if (std::strcmp(property, "margin-right") == 0) return CssDeclarationId::MarginRight;
	if (std::strcmp(property, "margin-bottom") == 0) return CssDeclarationId::MarginBottom;
	if (std::strcmp(property, "margin-left") == 0) return CssDeclarationId::MarginLeft;
	if (std::strcmp(property, "position") == 0) return CssDeclarationId::Position;
	if (std::strcmp(property, "inset") == 0) return CssDeclarationId::Inset;
	if (std::strcmp(property, "box-sizing") == 0) return CssDeclarationId::BoxSizing;
	if (std::strcmp(property, "float") == 0) return CssDeclarationId::Float;
	if (std::strcmp(property, "aspect-ratio") == 0) return CssDeclarationId::AspectRatio;
	if (std::strcmp(property, "margin-trim") == 0) return CssDeclarationId::MarginTrim;
	if (std::strcmp(property, "line-clamp") == 0) return CssDeclarationId::LineClamp;
	if (std::strcmp(property, "-webkit-line-clamp") == 0) return CssDeclarationId::WebkitLineClamp;
	if (std::strcmp(property, "max-lines") == 0) return CssDeclarationId::MaxLines;
	if (std::strcmp(property, "continue") == 0) return CssDeclarationId::Continue;
	if (std::strcmp(property, "block-ellipsis") == 0) return CssDeclarationId::BlockEllipsis;
	if (std::strcmp(property, "columns") == 0) return CssDeclarationId::Columns;
	if (std::strcmp(property, "column-count") == 0) return CssDeclarationId::ColumnCount;
	if (std::strcmp(property, "column-width") == 0) return CssDeclarationId::ColumnWidth;
	if (std::strcmp(property, "column-fill") == 0) return CssDeclarationId::ColumnFill;
	if (std::strcmp(property, "column-span") == 0) return CssDeclarationId::ColumnSpan;
	if (std::strcmp(property, "break-before") == 0) return CssDeclarationId::BreakBefore;
	if (std::strcmp(property, "break-after") == 0) return CssDeclarationId::BreakAfter;
	if (std::strcmp(property, "clear") == 0) return CssDeclarationId::Clear;
	if (std::strcmp(property, "direction") == 0) return CssDeclarationId::Direction;
	if (std::strcmp(property, "writing-mode") == 0) return CssDeclarationId::WritingMode;
	if (std::strcmp(property, "flex-flow") == 0) return CssDeclarationId::FlexFlow;
	if (std::strcmp(property, "row-gap") == 0) return CssDeclarationId::RowGap;
	if (std::strcmp(property, "column-gap") == 0) return CssDeclarationId::ColumnGap;
	if (std::strcmp(property, "order") == 0) return CssDeclarationId::Order;
	if (std::strcmp(property, "z-index") == 0) return CssDeclarationId::ZIndex;
	if (std::strcmp(property, "active-background-color") == 0 || std::strcmp(property, "active-background") == 0) return CssDeclarationId::ActiveBackgroundColor;
	if (std::strcmp(property, "contain") == 0) return CssDeclarationId::Contain;
	if (std::strcmp(property, "background-color") == 0) return CssDeclarationId::BackgroundColor;
	if (std::strcmp(property, "background-clip") == 0) return CssDeclarationId::BackgroundClip;
#if GEA_CSS_BACKGROUND_BLEND
	if (std::strcmp(property, "background-blend-mode") == 0) return CssDeclarationId::BackgroundBlendMode;
#endif
#if GEA_CSS_BORDER_IMAGE
	if (std::strcmp(property, "border-image") == 0) return CssDeclarationId::BorderImage;
	if (std::strcmp(property, "border-image-source") == 0) return CssDeclarationId::BorderImageSourceDeclaration;
	if (std::strcmp(property, "border-image-slice") == 0) return CssDeclarationId::BorderImageSliceDeclaration;
	if (std::strcmp(property, "border-image-width") == 0) return CssDeclarationId::BorderImageWidthDeclaration;
	if (std::strcmp(property, "border-image-outset") == 0) return CssDeclarationId::BorderImageOutsetDeclaration;
	if (std::strcmp(property, "border-image-repeat") == 0) return CssDeclarationId::BorderImageRepeatDeclaration;
#endif
	if (std::strcmp(property, "background-image") == 0) return CssDeclarationId::BackgroundImage;
	if (std::strcmp(property, "background") == 0) return CssDeclarationId::Background;
	if (std::strcmp(property, "background-size") == 0) return CssDeclarationId::BackgroundSize;
	if (std::strcmp(property, "background-position") == 0) return CssDeclarationId::BackgroundPosition;
	if (std::strcmp(property, "background-repeat") == 0) return CssDeclarationId::BackgroundRepeat;
	if (std::strcmp(property, "background-attachment") == 0) return CssDeclarationId::BackgroundAttachment;
	if (std::strcmp(property, "background-origin") == 0) return CssDeclarationId::BackgroundOrigin;
	if (std::strcmp(property, "object-fit") == 0) return CssDeclarationId::ObjectFit;
	if (std::strcmp(property, "color") == 0) return CssDeclarationId::Color;
	if (std::strcmp(property, "opacity") == 0) return CssDeclarationId::Opacity;
	if (std::strcmp(property, "border-color") == 0) return CssDeclarationId::BorderColor;
	if (std::strcmp(property, "border") == 0) return CssDeclarationId::Border;
	if (std::strcmp(property, "border-width") == 0) return CssDeclarationId::BorderWidth;
	if (std::strcmp(property, "border-top") == 0) return CssDeclarationId::BorderTop;
	if (std::strcmp(property, "border-right") == 0) return CssDeclarationId::BorderRight;
	if (std::strcmp(property, "border-bottom") == 0) return CssDeclarationId::BorderBottom;
	if (std::strcmp(property, "border-left") == 0) return CssDeclarationId::BorderLeft;
	if (std::strcmp(property, "border-top-width") == 0) return CssDeclarationId::BorderTopWidth;
	if (std::strcmp(property, "border-right-width") == 0) return CssDeclarationId::BorderRightWidth;
	if (std::strcmp(property, "border-bottom-width") == 0) return CssDeclarationId::BorderBottomWidth;
	if (std::strcmp(property, "border-left-width") == 0) return CssDeclarationId::BorderLeftWidth;
	if (std::strcmp(property, "border-top-color") == 0) return CssDeclarationId::BorderTopColor;
	if (std::strcmp(property, "border-right-color") == 0) return CssDeclarationId::BorderRightColor;
	if (std::strcmp(property, "border-bottom-color") == 0) return CssDeclarationId::BorderBottomColor;
	if (std::strcmp(property, "border-left-color") == 0) return CssDeclarationId::BorderLeftColor;
	if (std::strcmp(property, "border-style") == 0) return CssDeclarationId::BorderStyle;
	if (std::strcmp(property, "border-top-style") == 0) return CssDeclarationId::BorderTopStyle;
	if (std::strcmp(property, "border-right-style") == 0) return CssDeclarationId::BorderRightStyle;
	if (std::strcmp(property, "border-bottom-style") == 0) return CssDeclarationId::BorderBottomStyle;
	if (std::strcmp(property, "border-left-style") == 0) return CssDeclarationId::BorderLeftStyle;
	if (std::strcmp(property, "border-radius") == 0) return CssDeclarationId::BorderRadius;
	if (std::strcmp(property, "border-top-left-radius") == 0) return CssDeclarationId::BorderTopLeftRadius;
	if (std::strcmp(property, "border-top-right-radius") == 0) return CssDeclarationId::BorderTopRightRadius;
	if (std::strcmp(property, "border-bottom-right-radius") == 0) return CssDeclarationId::BorderBottomRightRadius;
	if (std::strcmp(property, "border-bottom-left-radius") == 0) return CssDeclarationId::BorderBottomLeftRadius;
	if (std::strcmp(property, "font-family") == 0) return CssDeclarationId::FontFamily;
	if (std::strcmp(property, "font-size") == 0) return CssDeclarationId::FontSize;
	if (std::strcmp(property, "font-stretch") == 0) return CssDeclarationId::FontStretch;
#if GEA_UI_SVG
	if (std::strcmp(property, "fill") == 0) return CssDeclarationId::SvgFill;
	if (std::strcmp(property, "stroke") == 0) return CssDeclarationId::SvgStroke;
	if (std::strcmp(property, "stroke-width") == 0) return CssDeclarationId::SvgStrokeWidth;
	if (std::strcmp(property, "fill-opacity") == 0) return CssDeclarationId::SvgFillOpacity;
	if (std::strcmp(property, "stroke-opacity") == 0) return CssDeclarationId::SvgStrokeOpacity;
	if (std::strcmp(property, "stroke-linecap") == 0) return CssDeclarationId::SvgStrokeLinecap;
	if (std::strcmp(property, "stroke-linejoin") == 0) return CssDeclarationId::SvgStrokeLinejoin;
	if (std::strcmp(property, "fill-rule") == 0) return CssDeclarationId::SvgFillRule;
#endif
	if (std::strcmp(property, "font-weight") == 0) return CssDeclarationId::FontWeight;
	if (std::strcmp(property, "line-height") == 0) return CssDeclarationId::LineHeight;
	if (std::strcmp(property, "text-align") == 0) return CssDeclarationId::TextAlign;
	if (std::strcmp(property, "text-align-last") == 0) return CssDeclarationId::TextAlignLast;
	if (std::strcmp(property, "text-wrap") == 0) return CssDeclarationId::TextWrap;
	if (std::strcmp(property, "text-wrap-style") == 0) return CssDeclarationId::TextWrapStyle;
#if GEA_CSS_TEXT_EMPHASIS
	if (std::strcmp(property, "text-emphasis") == 0) return CssDeclarationId::TextEmphasis;
	if (std::strcmp(property, "text-emphasis-style") == 0) return CssDeclarationId::TextEmphasisStyleDeclaration;
	if (std::strcmp(property, "text-emphasis-color") == 0) return CssDeclarationId::TextEmphasisColorDeclaration;
	if (std::strcmp(property, "text-emphasis-position") == 0) return CssDeclarationId::TextEmphasisPositionDeclaration;
#endif
#if GEA_CSS_TEXT_FILL_COLOR
	if (std::strcmp(property, "-webkit-text-fill-color") == 0) return CssDeclarationId::WebkitTextFillColor;
#endif
	if (std::strcmp(property, "vertical-align") == 0) return CssDeclarationId::VerticalAlign;
#if GEA_CSS_TABLES
	if (std::strcmp(property, "border-spacing") == 0) return CssDeclarationId::BorderSpacing;
	if (std::strcmp(property, "border-collapse") == 0) return CssDeclarationId::BorderCollapse;
#endif
	if (std::strcmp(property, "text-decoration") == 0 || std::strcmp(property, "text-decoration-line") == 0) return CssDeclarationId::TextDecoration;
	if (std::strcmp(property, "text-transform") == 0) return CssDeclarationId::TextTransform;
	if (std::strcmp(property, "letter-spacing") == 0) return CssDeclarationId::LetterSpacing;
	if (std::strcmp(property, "white-space") == 0) return CssDeclarationId::WhiteSpace;
	if (std::strcmp(property, "text-overflow") == 0) return CssDeclarationId::TextOverflow;
	if (std::strcmp(property, "transform-style") == 0) return CssDeclarationId::TransformStyle;
	if (std::strcmp(property, "visibility") == 0) return CssDeclarationId::Visibility;
	if (std::strcmp(property, "backface-visibility") == 0) return CssDeclarationId::BackfaceVisibility;
	if (std::strcmp(property, "pointer-events") == 0) return CssDeclarationId::PointerEvents;
	if (std::strcmp(property, "overflow") == 0) return CssDeclarationId::Overflow;
	if (std::strcmp(property, "overflow-x") == 0) return CssDeclarationId::OverflowX;
	if (std::strcmp(property, "overflow-y") == 0) return CssDeclarationId::OverflowY;
	if (std::strcmp(property, "mask-image") == 0 || std::strcmp(property, "-webkit-mask-image") == 0) return CssDeclarationId::MaskImage;
	if (std::strcmp(property, "transform") == 0) return CssDeclarationId::Transform;
	if (std::strcmp(property, "translate") == 0) return CssDeclarationId::Translate;
	if (std::strcmp(property, "rotate") == 0) return CssDeclarationId::Rotate;
	if (std::strcmp(property, "scale") == 0) return CssDeclarationId::Scale;
	if (std::strcmp(property, "filter") == 0) return CssDeclarationId::Filter;
	if (std::strcmp(property, "box-shadow") == 0) return CssDeclarationId::BoxShadow;
	if (std::strcmp(property, "transform-origin") == 0) return CssDeclarationId::TransformOrigin;
	if (std::strcmp(property, "perspective") == 0) return CssDeclarationId::Perspective;
	if (std::strcmp(property, "perspective-origin") == 0) return CssDeclarationId::PerspectiveOrigin;
	return CssDeclarationId::Unknown;
}

CssDeclarationId classifyDeclaration(const CssText &property)
{
	return classifyDeclaration(property.c_str());
}

CssDeclarationId classifyDeclaration(const std::string &property)
{
	return classifyDeclaration(property.c_str());
}

CssRuleProperty rulePropertyKind(CssDeclarationId declaration)
{
	if (declaration == CssDeclarationId::Custom) return CssRuleProperty::Custom;
	if (declaration == CssDeclarationId::Animation) return CssRuleProperty::Animation;
	return CssRuleProperty::Other;
}

constexpr std::uint16_t kNoCompiledCssValue = 0xFFFFu;
constexpr std::uint16_t kNoCompiledCssAnimationSpec = 0xFFFFu;
constexpr std::uint16_t kNoCompiledCssBackground = 0xFFFFu;
constexpr std::uint16_t kNoCompiledCssGridTemplate = 0xFFFFu;
constexpr std::uint16_t kNoCompiledCssLengthExpression = 0xFFFFu;
constexpr std::uint16_t kNoCssRuleText = 0xFFFFu;
constexpr std::uint16_t kNoSelectorPlan = 0xFFFFu;
constexpr std::uint16_t kNoMediaConditionPlan = 0xFFFFu;

#ifndef GEA_COMPILED_CSS_VALUE_MASK
#define GEA_COMPILED_CSS_VALUE_MASK \
	(kCssCompiledFeatureKeyword | kCssCompiledFeatureColor | kCssCompiledFeatureOpacity | \
	 kCssCompiledFeatureSize | kCssCompiledFeaturePosition | kCssCompiledFeatureBox | \
	 kCssCompiledFeatureLength | kCssCompiledFeatureOrigin | kCssCompiledFeatureTransformScalar | \
	 kCssCompiledFeatureTransform | kCssCompiledFeatureBackground | kCssCompiledFeatureEffects | \
	 kCssCompiledFeatureGridTemplate | kCssCompiledFeatureNumber)
#endif
#ifndef GEA_INLINE_COMPILED_STYLE_CACHE_ENTRIES
#define GEA_INLINE_COMPILED_STYLE_CACHE_ENTRIES 32
#endif

constexpr std::uint32_t kCssCompiledFeatureKeyword = 1u << 0;
constexpr std::uint32_t kCssCompiledFeatureColor = 1u << 1;
constexpr std::uint32_t kCssCompiledFeatureOpacity = 1u << 2;
constexpr std::uint32_t kCssCompiledFeatureSize = 1u << 3;
constexpr std::uint32_t kCssCompiledFeaturePosition = 1u << 4;
constexpr std::uint32_t kCssCompiledFeatureBox = 1u << 5;
constexpr std::uint32_t kCssCompiledFeatureLength = 1u << 6;
constexpr std::uint32_t kCssCompiledFeatureOrigin = 1u << 7;
constexpr std::uint32_t kCssCompiledFeatureTransformScalar = 1u << 8;
constexpr std::uint32_t kCssCompiledFeatureTransform = 1u << 9;
constexpr std::uint32_t kCssCompiledFeatureBackground = 1u << 10;
constexpr std::uint32_t kCssCompiledFeatureEffects = 1u << 11;
constexpr std::uint32_t kCssCompiledFeatureGridTemplate = 1u << 12;
constexpr std::uint32_t kCssCompiledFeatureNumber = 1u << 13;
constexpr int kInlineCompiledStyleCacheEntries = GEA_INLINE_COMPILED_STYLE_CACHE_ENTRIES;
static_assert(kInlineCompiledStyleCacheEntries >= 0);

constexpr bool compiledCssValueFeatureEnabled(std::uint32_t feature)
{
	return (static_cast<std::uint32_t>(GEA_COMPILED_CSS_VALUE_MASK) & feature) != 0u;
}

enum class CssCompiledKind : std::uint8_t {
	None,
	Noop,
	DirectProperty,
	DirectPropertyGroup,
	Keyword,
	Number,
	Length,
	Size,
	PositionOffset,
	Box,
	Color,
	ColorVar,
	Opacity,
	Rotate,
	Scale,
	OriginPair,
	Transform,
	LineHeight,
	Background,
	BackgroundSize,
	FilterBlur,
	BoxShadow,
	GridTemplate,
	Flex,
	FlexBasis,
	BorderShorthand,
	BorderSideShorthand,
	BorderRadius
};

enum class CssLengthUnit : std::uint8_t {
	Invalid,
	Raw,
	Px,
	Percent,
	Vw,
	Vh,
	Vmin,
	Vmax,
	Dvw,
	Dvh,
	Auto,
	Expression,
	Ch,
	Em,
	Rem,
	Lh,
	Rlh
};

struct CssLengthSpec {
	float value = 0.0f;
	CssLengthUnit unit = CssLengthUnit::Invalid;
};

enum class CssLengthExpressionKind : std::uint8_t {
	Add,
	Subtract,
	Multiply,
	Divide,
	Min,
	Max,
	Clamp,
	Var
};

struct CssLengthExpression {
	CssLengthExpressionKind kind = CssLengthExpressionKind::Add;
	CssLengthSpec a;
	CssLengthSpec b;
	CssLengthSpec c;
	float scalar = 0.0f;
	CssAtomId nameAtom = kInvalidCssAtom;
	std::uint8_t hasFallback = 0;
};

// Preserve fractions through expressions; each consuming property chooses its
// final device-pixel conversion (ordinary rounding or border-width snapping).
struct ResolvedCssLength {
	float value = 0;
	bool isPercent = false;
	bool isAuto = false;
	ResolvedCssLength() = default;
	ResolvedCssLength(double length, bool percent, bool automatic)
	    : value(static_cast<float>(length)), isPercent(percent), isAuto(automatic) {}
};

struct CachedCssColor {
	NodeCustomProperty::ColorValue styleColor = 0;
	NodeCustomProperty::ColorValue nativeColor = 0;
	std::uint8_t alpha = 255;
	bool valid = false;
};

struct CssBackgroundPair {
	CssLengthSpec x, y;
	int a = 0, b = 0;
};
std::vector<std::vector<CssBackgroundPair>> &backgroundPlacementLists()
{
	static std::vector<std::vector<CssBackgroundPair>> lists;
	return lists;
}
int storeBackgroundPlacementList(const std::vector<CssBackgroundPair> &list)
{
	auto &lists = backgroundPlacementLists();
	for (std::size_t i = 0; i < lists.size(); ++i) {
		if (lists[i].size() != list.size()) continue;
		bool equal = true;
		for (std::size_t j = 0; j < list.size(); ++j) {
			const auto &a = lists[i][j], &b = list[j];
			equal &= a.x.unit == b.x.unit && a.x.value == b.x.value && a.y.unit == b.y.unit && a.y.value == b.y.value && a.a == b.a && a.b == b.b;
		}
		if (equal) return static_cast<int>(i);
	}
	lists.push_back(list); return static_cast<int>(lists.size()-1);
}

#if GEA_CSS_BACKGROUND_IMAGES
// The url() layers of each background, by handle (RareStyle::bg_image_list).
std::vector<std::vector<StyleValues::BackgroundImageLayer>> &backgroundImageLists()
{
	static std::vector<std::vector<StyleValues::BackgroundImageLayer>> lists;
	return lists;
}
int storeBackgroundImageList(const std::vector<StyleValues::BackgroundImageLayer> &list)
{
	auto &lists = backgroundImageLists();
	for (std::size_t i = 0; i < lists.size(); ++i)
		if (std::equal(list.begin(), list.end(), lists[i].begin(), lists[i].end(),
		               [](const auto &a, const auto &b) { return a.layer == b.layer && a.image == b.image; })) return static_cast<int>(i);
	lists.push_back(list);
	return static_cast<int>(lists.size() - 1);
}
// The stylesheet's url() images by path. Each holds one ImageStore reference,
// so the image outlives its host cache, released when the compiled
// backgrounds are cleared.
std::vector<std::pair<std::string, int>> &backgroundUrlImages()
{
	static std::vector<std::pair<std::string, int>> images;
	return images;
}
#endif

struct CssCompiledValue {
	CssCompiledKind kind = CssCompiledKind::None;
	CssDeclarationId declaration = CssDeclarationId::Unknown;
	std::uint16_t flags = 0;
	std::uint8_t aux = 0;
	CssLengthSpec lengths[4];
	// Five direct-property pairs (the line-clamp and border-image shorthands)
	// are the largest scalar payload. Transform rotation and scale occupy slots
	// 0..5; translations use lengths[].
	std::int32_t values[10]{};
};

CssLengthSpec cssLengthSpecForStatic(StaticStyleLengthSpec spec);
struct CssCompiledBackground;
std::vector<CssCompiledBackground> &compiledCssBackgrounds();

struct CssCompiledLinearGradient {
	std::int32_t fromStyleColor = 0;
	style_color_t fromNativeColor = 0;
	style_color_t midNativeColor = 0;
	style_color_t toNativeColor = 0;
	CssAtomId fromColorAtom = kInvalidCssAtom;
	CssAtomId midColorAtom = kInvalidCssAtom;
	CssAtomId toColorAtom = kInvalidCssAtom;
	std::uint8_t fromAlpha = 255;
	std::uint8_t midAlpha = 255;
	std::uint8_t toAlpha = 255;
	std::uint16_t midStopPermille = 500;
	std::uint16_t toStopPermille = 1000;
	std::uint8_t hasMid = 0;
	std::uint8_t fromColorHasFallback = 0;
	std::uint8_t midColorHasFallback = 0;
	std::uint8_t toColorHasFallback = 0;
	std::int16_t angleTenths = 1800;
	// Interpolation space (gradient_space::pack), 0 for sRGB.
	std::uint8_t space = 0;
};

struct CssCompiledRadialGradient {
	style_color_t fromNativeColor = 0;
	style_color_t toNativeColor = 0;
	CssAtomId fromColorAtom = kInvalidCssAtom;
	CssAtomId toColorAtom = kInvalidCssAtom;
	std::uint8_t fromAlpha = 255;
	std::uint8_t toAlpha = 255;
	std::uint8_t fromColorHasFallback = 0;
	std::uint8_t toColorHasFallback = 0;
	std::uint16_t stopPermille = 1000;
	std::uint16_t fromStop = 0;
	std::uint8_t units = 0;
	std::int16_t cxPermille = 500;
	std::int16_t cyPermille = 500;
	std::int16_t rxPermille = 1000;
	std::int16_t ryPermille = 1000;
};

struct CssCompiledBackground {
	std::uint16_t gradientLayer = 0, overlayLayer = 0, radialLayer = 0;
	std::uint16_t layerCount = 1;
	std::uint16_t clip = 0;
	std::int32_t colorStyle = 0;
	std::uint8_t colorAlpha = 0;
	CssCompiledLinearGradient gradient;
	CssCompiledLinearGradient overlayGradient;
	CssCompiledRadialGradient radialGradient;
	CssLengthSpec gridLineX;
	CssLengthSpec gridLineY;
	style_color_t gridColor = 0;
	std::uint8_t gridAlpha = 255;
	std::uint8_t gridAxes = 0;
	std::uint8_t hasGridLineX = 0;
	std::uint8_t hasGridLineY = 0;
	std::uint8_t hasGradient = 0;
	std::uint8_t hasOverlayGradient = 0;
	std::uint8_t hasRadialGradient = 0;
#if GEA_CSS_BACKGROUND_IMAGES
	std::int32_t imageList = -1; // storeBackgroundImageList handle of the url() layers
#endif
	// The placement longhands a shorthand sets beside its layers, as
	// storeBackgroundPlacementList handles; -1 keeps a longhand's initial value.
	std::int32_t sizeList = -1, positionList = -1, repeatList = -1, attachmentList = -1, originList = -1;
};

constexpr bool hasBackgroundImageList([[maybe_unused]] const CssCompiledBackground &background)
{
#if GEA_CSS_BACKGROUND_IMAGES
	return background.imageList >= 0;
#else
	return false;
#endif
}

struct CssCompiledGridTrack {
	std::int8_t type = 0;
	std::int16_t value = 0;
	CssLengthSpec length;
};

struct CssCompiledGridTemplate {
	std::uint8_t count = 0;
	// RareStyle::grid_column_repeat's encoding of an automatic repeat.
	std::uint8_t autoRepeat = 0;
	CssCompiledGridTrack tracks[kMaxGridTracks];
};

std::uint16_t compileCssValue(CssDeclarationId declaration, const CssText &value);
int containmentValue(const std::string &value);

std::uint16_t compileCustomPropertyValue(const CssText &value);
#if GEA_CSS_ANIMATIONS
std::uint16_t compileCssAnimationSpec(const CssText &value);
#endif
std::uint16_t compileSelectorPlan(const CssText &selector);
std::uint16_t compileMediaConditionPlan(const CssText &condition);
void clearCompiledCssBackgrounds();
void clearCompiledCssGridTemplates();
void clearCompiledCssLengthExpressions();
void clearStaticLengthExpressionResolutionCache();

struct CssRule {
	enum class SelectorType : std::uint8_t {
		Class,
		Element,
		Selector
	};

	enum class PseudoElement : std::uint8_t {
		None,
		Before,
		After,
		FirstLine,
		Unsupported
	};

	SelectorType selectorType;
	PseudoElement pseudoElement;
	CssRuleProperty propertyKind;
	CssDeclarationId declaration;
	std::uint16_t compiledValue;
#if GEA_CSS_ANIMATIONS
	std::uint16_t compiledAnimationSpec;
#endif
	CssAtomId selectorAtom;
	CssAtomId propertyAtom;
	int16_t selectorTagId;
	std::uint16_t selectorPlan;
	std::uint16_t mediaPlan;
	std::uint16_t propertyText;
	std::uint16_t valueText;
	std::uint16_t mediaText;
	bool userAgent = false;
	// A flow-relative longhand: `declaration` is its horizontal-tb ltr
	// mapping, which the cascade moves to each element's writing mode and
	// direction (flowRelativeDeclaration). Such a rule keeps its value text.
	bool logical = false;
#if defined(GEA_NATIVE_DEBUGGER) && GEA_NATIVE_DEBUGGER
	std::string debuggerSelector;
#endif
};

struct CssKeyframeRule {
	int offsetPermille;
	CssAtomId nameAtom;
	CssRuleProperty propertyKind;
	CssDeclarationId declaration;
	std::uint16_t compiledValue;
	std::uint16_t valueText;
};

struct SelectorTextSlice {
	const char *data = "";
	std::size_t length = 0;
	CssRule::PseudoElement pseudo = CssRule::PseudoElement::None;
};

bool asciiEqualsIgnoreCaseTrimmed(const char *text, std::size_t length, const char *expected)
{
	if (!text || !expected) return false;
	while (length > 0 && static_cast<unsigned char>(*text) <= ' ') {
		++text;
		--length;
	}
	while (length > 0 && static_cast<unsigned char>(text[length - 1]) <= ' ') --length;
	const std::size_t expectedLength = std::strlen(expected);
	if (length != expectedLength) return false;
	for (std::size_t i = 0; i < length; ++i) {
		const char lhs = static_cast<char>(std::tolower(static_cast<unsigned char>(text[i])));
		if (lhs != expected[i]) return false;
	}
	return true;
}

SelectorTextSlice selectorTextWithoutPseudo(const char *selectorText, std::size_t selectorLength)
{
	SelectorTextSlice out;
	out.data = selectorText ? selectorText : "";
	out.length = selectorText ? selectorLength : 0;
	for (std::size_t i = 0; i + 1 < out.length; ++i) {
		if (out.data[i] != ':' || out.data[i + 1] != ':') continue;
		std::size_t selectorEnd = i;
		while (selectorEnd > 0 && static_cast<unsigned char>(out.data[selectorEnd - 1]) <= ' ') --selectorEnd;
		const char *name = out.data + i + 2;
		const std::size_t nameLength = out.length - i - 2;
		out.length = selectorEnd;
		if (asciiEqualsIgnoreCaseTrimmed(name, nameLength, "before")) {
			out.pseudo = CssRule::PseudoElement::Before;
		} else if (asciiEqualsIgnoreCaseTrimmed(name, nameLength, "after")) {
			out.pseudo = CssRule::PseudoElement::After;
		} else if (asciiEqualsIgnoreCaseTrimmed(name, nameLength, "first-line")) {
			out.pseudo = CssRule::PseudoElement::FirstLine;
		} else {
			out.pseudo = CssRule::PseudoElement::Unsupported;
		}
		return out;
	}
	return out;
}

enum class StyleApplicationSource {
	Inline,
	ClassRule
};

enum class LengthAxis {
	None,
	Horizontal,
	Vertical
};

bool propertyAffectsDescendantStyle(Property property);
void recomputeDescendantClassStyles(int node);
void recomputeSubtreeClassStyles(int node);
void setStyleValue(const NodeHandle &node, Property property, int value, StyleApplicationSource source);
void setValidatedStyleValue(const NodeHandle &node, int id, Property property, int value, StyleApplicationSource source);
void setInlineStyleValue(int nodeId, Property property, int value);
struct ActiveRulePlan;
#if GEA_CSS_ANIMATIONS
void primeCssAnimationsForNode(int node, const ActiveRulePlan *activePlan = nullptr);
void primeCssTransitionsForNode(int node, const ComputedStyle &before, const ActiveRulePlan &plan);
bool inlineTransitionBefore(int node, Property property, double &before);
void applyInlineTransition(int node, Property property, double before);
#endif
int parseOriginPart(const std::string &part, int fallback);

// File-scope lazy pointer rather than a function-local static: the static-local
// guard is not inlined on this Xtensa toolchain, so a Meyers singleton pays a
// __cxa_guard_acquire CALL per access, and rules() is iterated per node during
// every class-style recompute. Single-threaded UI access, so no guard needed.
std::vector<CssRule> *g_rules = nullptr;

std::vector<CssRule> &rules()
{
	if (!g_rules) g_rules = new std::vector<CssRule>();
	return *g_rules;
}

std::vector<CssKeyframeRule> &keyframeRules()
{
	static std::vector<CssKeyframeRule> list;
	return list;
}

struct DenseRuleBucketSpan {
	const int *data = nullptr;
	std::size_t count = 0;

	bool empty() const { return count == 0; }
};

struct DenseRuleBuckets {
	struct PendingEntry {
		std::uint16_t key;
		int value;
	};

	std::vector<PendingEntry> pending;
	std::vector<int> values;
	std::vector<std::uint32_t> offsets;
	std::size_t nonEmpty = 0;
	std::uint16_t maxKey = 0;
	bool hasPending = false;

	void clear()
	{
		pending.clear();
		values.clear();
		offsets.clear();
		nonEmpty = 0;
		maxKey = 0;
		hasPending = false;
	}

	void add(int key, int value)
	{
		if (key < 0 || key > 0xFFFF) return;
		const std::size_t index = static_cast<std::size_t>(key);
		pending.push_back({static_cast<std::uint16_t>(index), value});
		if (index > maxKey) maxKey = static_cast<std::uint16_t>(index);
		hasPending = true;
	}

	void finalize()
	{
		values.clear();
		offsets.clear();
		nonEmpty = 0;
		if (pending.empty()) {
			hasPending = false;
			return;
		}
		offsets.assign(static_cast<std::size_t>(maxKey) + 2, 0);
		for (const PendingEntry &entry : pending)
			++offsets[static_cast<std::size_t>(entry.key) + 1];
		std::uint32_t running = 0;
		for (std::size_t key = 0; key + 1 < offsets.size(); ++key) {
			const std::uint32_t count = offsets[key + 1];
			if (count != 0) ++nonEmpty;
			offsets[key] = running;
			running += count;
		}
		offsets.back() = running;
		values.resize(pending.size());
		for (const PendingEntry &entry : pending) {
			const std::size_t index = static_cast<std::size_t>(entry.key);
			values[offsets[index]++] = entry.value;
		}
		for (std::size_t i = offsets.size() - 1; i > 0; --i)
			offsets[i] = offsets[i - 1];
		offsets[0] = 0;
		std::vector<PendingEntry>().swap(pending);
		hasPending = false;
	}

	DenseRuleBucketSpan get(int key) const
	{
		if (key < 0 || hasPending) return {};
		const std::size_t index = static_cast<std::size_t>(key);
		if (index + 1 >= offsets.size()) return {};
		const std::uint32_t begin = offsets[index];
		const std::uint32_t end = offsets[index + 1];
		if (begin == end) return {};
		return {values.data() + begin, static_cast<std::size_t>(end - begin)};
	}

	bool empty() const { return nonEmpty == 0; }
};

struct KeyframeRuleIndex {
	bool valid = false;
	DenseRuleBuckets byName;
};

#if GEA_CSS_ANIMATIONS
KeyframeRuleIndex g_keyframeRuleIndex;
#endif

struct DenseIdSet {
	std::vector<std::uint8_t> bits;
	std::size_t count = 0;

	void clear()
	{
		std::fill(bits.begin(), bits.end(), 0);
		count = 0;
	}

	void insert(int key)
	{
		if (key < 0) return;
		const std::size_t index = static_cast<std::size_t>(key);
		if (index >= bits.size()) bits.resize(index + 1, 0);
		if (bits[index] == 0) {
			bits[index] = 1;
			++count;
		}
	}

	bool contains(int key) const
	{
		if (key < 0) return false;
		const std::size_t index = static_cast<std::size_t>(key);
		return index < bits.size() && bits[index] != 0;
	}

	bool empty() const { return count == 0; }
};

void invalidateKeyframeRuleIndex()
{
#if GEA_CSS_ANIMATIONS
	g_keyframeRuleIndex.valid = false;
#endif
}

void clearKeyframeRuleIndex()
{
#if GEA_CSS_ANIMATIONS
	g_keyframeRuleIndex.byName.clear();
	g_keyframeRuleIndex.valid = false;
#endif
}

#if GEA_CSS_ANIMATIONS
void rebuildKeyframeRuleIndexIfNeeded()
{
	if (g_keyframeRuleIndex.valid) return;
	g_keyframeRuleIndex.byName.clear();
	const auto &list = keyframeRules();
	for (int i = 0; i < static_cast<int>(list.size()); ++i) {
		if (list[i].nameAtom == kInvalidCssAtom) continue;
		g_keyframeRuleIndex.byName.add(list[i].nameAtom, i);
	}
	g_keyframeRuleIndex.byName.finalize();
	g_keyframeRuleIndex.valid = true;
}

DenseRuleBucketSpan keyframeRuleIndicesForName(CssAtomId name)
{
	if (name == kInvalidCssAtom) return {};
	rebuildKeyframeRuleIndexIfNeeded();
	return g_keyframeRuleIndex.byName.get(name);
}

#endif

std::vector<CssCompiledValue> &compiledCssValues()
{
	static std::vector<CssCompiledValue> list;
	return list;
}

std::vector<CssText> &cssRuleTexts()
{
	static std::vector<CssText> list;
	return list;
}

void clearCssRuleTexts()
{
	cssRuleTexts().clear();
}

std::uint16_t storeCssRuleText(CssText text)
{
	if (text.empty()) return kNoCssRuleText;
	auto &list = cssRuleTexts();
	if (list.size() >= kNoCssRuleText) return kNoCssRuleText;
	list.push_back(std::move(text));
	return static_cast<std::uint16_t>(list.size() - 1);
}

const CssText &cssRuleTextForHandle(std::uint16_t handle)
{
	static const CssText empty;
	const auto &list = cssRuleTexts();
	return handle < list.size() ? list[handle] : empty;
}

std::uint16_t storeDirectPropertyCompiledValue(Property property, int value)
{
	auto &list = compiledCssValues();
	if (list.size() >= kNoCompiledCssValue) return kNoCompiledCssValue;
	CssCompiledValue compiled;
	compiled.kind = CssCompiledKind::DirectProperty;
	compiled.values[0] = static_cast<int>(property);
	compiled.values[1] = value;
	list.push_back(compiled);
	return static_cast<std::uint16_t>(list.size() - 1);
}

// CssCompiledValue::values holds up to five property/value pairs; aux holds the
// count. lineClampWrites and borderImageWrites fill all five, and the line-clamp
// writer runs whatever the feature gates say.
constexpr int kDirectPropertyGroupCapacity = 5;
static_assert(2 * kDirectPropertyGroupCapacity <= static_cast<int>(sizeof(CssCompiledValue::values) / sizeof(CssCompiledValue::values[0])));

std::uint16_t storeDirectPropertyGroupCompiledValue(std::initializer_list<StaticStylePropertyValue> properties)
{
	auto &list = compiledCssValues();
	if (list.size() >= kNoCompiledCssValue) return kNoCompiledCssValue;
	CssCompiledValue compiled;
	compiled.kind = CssCompiledKind::DirectPropertyGroup;
	int count = 0;
	for (const StaticStylePropertyValue &entry : properties) {
		if (count >= kDirectPropertyGroupCapacity) break;
		compiled.values[count * 2] = static_cast<int>(entry.property);
		compiled.values[1 + count * 2] = entry.value;
		count++;
	}
	if (count == 0) return kNoCompiledCssValue;
	compiled.aux = static_cast<std::uint8_t>(count);
	list.push_back(compiled);
	return static_cast<std::uint16_t>(list.size() - 1);
}

int clampStaticCssColorChannel(int value)
{
	return std::clamp(value, 0, 255);
}

std::uint16_t storeStaticColorCompiledValue(CssDeclarationId declaration, int r, int g, int b, int a)
{
	auto &list = compiledCssValues();
	if (list.size() >= kNoCompiledCssValue) return kNoCompiledCssValue;
	const int cr = clampStaticCssColorChannel(r);
	const int cg = clampStaticCssColorChannel(g);
	const int cb = clampStaticCssColorChannel(b);
	CssCompiledValue compiled;
	compiled.kind = CssCompiledKind::Color;
	compiled.declaration = declaration;
	compiled.values[0] = static_cast<std::int32_t>(gea::framework::graphics::pixel::nativeStyleValue(cr, cg, cb));
	compiled.values[1] = static_cast<std::int32_t>(gea::framework::graphics::pixel::nativeColor(cr, cg, cb));
	compiled.values[2] = clampStaticCssColorChannel(a);
	list.push_back(compiled);
	return static_cast<std::uint16_t>(list.size() - 1);
}

std::uint16_t storeStaticColorVarCompiledValue(CssDeclarationId declaration,
                                               const char *name,
                                               bool hasFallback,
                                               int r,
                                               int g,
                                               int b,
                                               int a)
{
	auto &list = compiledCssValues();
	if (list.size() >= kNoCompiledCssValue) return kNoCompiledCssValue;
	const int cr = clampStaticCssColorChannel(r);
	const int cg = clampStaticCssColorChannel(g);
	const int cb = clampStaticCssColorChannel(b);
	CssCompiledValue compiled;
	compiled.kind = CssCompiledKind::ColorVar;
	compiled.declaration = declaration;
	compiled.values[0] = static_cast<std::int32_t>(internCssAtom(name ? name : ""));
	compiled.aux = hasFallback ? 1 : 0;
	if (hasFallback) {
		compiled.values[1] = static_cast<std::int32_t>(gea::framework::graphics::pixel::nativeStyleValue(cr, cg, cb));
		compiled.values[2] = static_cast<std::int32_t>(gea::framework::graphics::pixel::nativeColor(cr, cg, cb));
		compiled.values[3] = clampStaticCssColorChannel(a);
	}
	list.push_back(compiled);
	return static_cast<std::uint16_t>(list.size() - 1);
}

std::uint16_t storeStaticFontFamilyCompiledValue(const char *family)
{
	auto &list = compiledCssValues();
	if (list.size() >= kNoCompiledCssValue) return kNoCompiledCssValue;
	CssCompiledValue compiled;
	compiled.kind = CssCompiledKind::Keyword;
	compiled.declaration = CssDeclarationId::FontFamily;
	compiled.values[0] = gea::framework::graphics::FontRegistry::familyId(family ? family : "");
	list.push_back(compiled);
	return static_cast<std::uint16_t>(list.size() - 1);
}

std::uint16_t storeStaticLineHeightCompiledValue(StaticStyleLineHeightKind kind,
                                                 StaticStyleLengthSpec value)
{
	auto &list = compiledCssValues();
	if (list.size() >= kNoCompiledCssValue) return kNoCompiledCssValue;
	CssCompiledValue compiled;
	compiled.kind = CssCompiledKind::LineHeight;
	compiled.declaration = CssDeclarationId::LineHeight;
	compiled.lengths[0] = cssLengthSpecForStatic(value);
	switch (kind) {
	case StaticStyleLineHeightKind::Normal:
		compiled.aux = 0;
		break;
	case StaticStyleLineHeightKind::Scalar:
		compiled.aux = 1;
		compiled.lengths[0].unit = CssLengthUnit::Raw;
		break;
	case StaticStyleLineHeightKind::Percent:
		compiled.aux = 2;
		compiled.lengths[0].unit = CssLengthUnit::Percent;
		break;
	case StaticStyleLineHeightKind::Length:
		compiled.aux = 3;
		break;
	}
	list.push_back(compiled);
	return static_cast<std::uint16_t>(list.size() - 1);
}

std::uint16_t storeStaticFlexCompiledValue(int grow, StaticStyleLengthSpec basis, bool hasBasis)
{
	auto &list = compiledCssValues();
	if (list.size() >= kNoCompiledCssValue) return kNoCompiledCssValue;
	CssCompiledValue compiled;
	compiled.kind = CssCompiledKind::Flex;
	compiled.declaration = CssDeclarationId::Flex;
	compiled.values[0] = grow;
	compiled.values[1] = 1; // The compact API uses the initial flex-shrink value.
	compiled.aux = hasBasis ? 1 : 0;
	if (hasBasis) compiled.lengths[0] = cssLengthSpecForStatic(basis);
	list.push_back(compiled);
	return static_cast<std::uint16_t>(list.size() - 1);
}

std::uint16_t storeStaticBorderCompiledValue(StaticStyleLengthSpec width,
                                             int r,
                                             int g,
                                             int b,
                                             int a)
{
	auto &list = compiledCssValues();
	if (list.size() >= kNoCompiledCssValue) return kNoCompiledCssValue;
	const int cr = clampStaticCssColorChannel(r);
	const int cg = clampStaticCssColorChannel(g);
	const int cb = clampStaticCssColorChannel(b);
	CssCompiledValue compiled;
	compiled.kind = CssCompiledKind::BorderShorthand;
	compiled.declaration = CssDeclarationId::Border;
	compiled.aux = 1;
	compiled.lengths[0] = cssLengthSpecForStatic(width);
	compiled.values[0] = static_cast<std::int32_t>(gea::framework::graphics::pixel::nativeStyleValue(cr, cg, cb));
	compiled.values[1] = clampStaticCssColorChannel(a);
	compiled.values[2] = 0;  // solid: the build only emits this rule for solid/double
	list.push_back(compiled);
	return static_cast<std::uint16_t>(list.size() - 1);
}

style_color_t staticNativeColor(StaticStyleColor color)
{
	return gea::framework::graphics::pixel::nativeColor(clampStaticCssColorChannel(color.r),
	                                                    clampStaticCssColorChannel(color.g),
	                                                    clampStaticCssColorChannel(color.b));
}

std::int32_t staticStyleColorValue(StaticStyleColor color)
{
	return static_cast<std::int32_t>(gea::framework::graphics::pixel::nativeStyleValue(
	    clampStaticCssColorChannel(color.r),
	    clampStaticCssColorChannel(color.g),
	    clampStaticCssColorChannel(color.b)));
}

std::uint16_t staticStopPermille(int value, int fallback, int maxValue)
{
	if (value < 0) value = fallback;
	if (value < 0) value = 0;
	if (value > maxValue) value = maxValue;
	return static_cast<std::uint16_t>(value);
}

CssCompiledLinearGradient staticLinearGradient(StaticStyleLinearGradient gradient)
{
	CssCompiledLinearGradient out;
	out.fromStyleColor = staticStyleColorValue(gradient.from);
	out.fromNativeColor = staticNativeColor(gradient.from);
	out.fromAlpha = static_cast<std::uint8_t>(clampStaticCssColorChannel(gradient.from.a));
	out.toNativeColor = staticNativeColor(gradient.to);
	out.toAlpha = static_cast<std::uint8_t>(clampStaticCssColorChannel(gradient.to.a));
	out.hasMid = gradient.hasMid ? 1 : 0;
	out.midStopPermille = staticStopPermille(gradient.midStopPermille, 500, 1000);
	int toStop = gradient.toStopPermille;
	if (toStop <= 0) toStop = 1;
	if (gradient.hasMid && toStop <= static_cast<int>(out.midStopPermille))
		toStop = static_cast<int>(out.midStopPermille) + 1;
	out.toStopPermille = staticStopPermille(toStop, 1000, 60000);
	if (gradient.hasMid) {
		out.midNativeColor = staticNativeColor(gradient.mid);
		out.midAlpha = static_cast<std::uint8_t>(clampStaticCssColorChannel(gradient.mid.a));
	} else {
		out.midNativeColor = 0;
		out.midAlpha = 255;
	}
	out.angleTenths = static_cast<std::int16_t>(std::clamp(gradient.angleTenths, -32768, 32767));
	return out;
}

CssAtomId staticColorRefAtom(StaticStyleColorRef color)
{
	if (!color.varName || color.varName[0] == '\0') return kInvalidCssAtom;
	return internCssAtom(color.varName);
}

void applyStaticLinearGradientColorRef(CssCompiledLinearGradient &out,
                                       StaticStyleColorRef color,
                                       int slot)
{
	const CssAtomId atom = staticColorRefAtom(color);
	const style_color_t nativeColor = staticNativeColor(color.fallback);
	const std::uint8_t alpha = atom == kInvalidCssAtom || color.hasFallback
	    ? static_cast<std::uint8_t>(clampStaticCssColorChannel(color.fallback.a))
	    : 255;
	const std::uint8_t hasFallback = color.hasFallback ? 1 : 0;
	if (slot == 0) {
		out.fromStyleColor = staticStyleColorValue(color.fallback);
		out.fromNativeColor = nativeColor;
		out.fromAlpha = alpha;
		out.fromColorAtom = atom;
		out.fromColorHasFallback = hasFallback;
	} else if (slot == 1) {
		out.midNativeColor = nativeColor;
		out.midAlpha = alpha;
		out.midColorAtom = atom;
		out.midColorHasFallback = hasFallback;
	} else {
		out.toNativeColor = nativeColor;
		out.toAlpha = alpha;
		out.toColorAtom = atom;
		out.toColorHasFallback = hasFallback;
	}
}

CssCompiledLinearGradient staticLinearGradientRef(StaticStyleLinearGradientRef gradient)
{
	CssCompiledLinearGradient out;
	applyStaticLinearGradientColorRef(out, gradient.from, 0);
	applyStaticLinearGradientColorRef(out, gradient.to, 2);
	out.hasMid = gradient.hasMid ? 1 : 0;
	out.midStopPermille = staticStopPermille(gradient.midStopPermille, 500, 1000);
	int toStop = gradient.toStopPermille;
	if (toStop <= 0) toStop = 1;
	if (gradient.hasMid && toStop <= static_cast<int>(out.midStopPermille))
		toStop = static_cast<int>(out.midStopPermille) + 1;
	out.toStopPermille = staticStopPermille(toStop, 1000, 60000);
	if (gradient.hasMid) {
		applyStaticLinearGradientColorRef(out, gradient.mid, 1);
	} else {
		out.midNativeColor = 0;
		out.midAlpha = 255;
	}
	out.angleTenths = static_cast<std::int16_t>(std::clamp(gradient.angleTenths, -32768, 32767));
	return out;
}

void applyStaticRadialGradientColorRef(CssCompiledRadialGradient &out,
                                       StaticStyleColorRef color,
                                       bool from)
{
	const CssAtomId atom = staticColorRefAtom(color);
	const style_color_t nativeColor = staticNativeColor(color.fallback);
	const std::uint8_t alpha = atom == kInvalidCssAtom || color.hasFallback
	    ? static_cast<std::uint8_t>(clampStaticCssColorChannel(color.fallback.a))
	    : 255;
	if (from) {
		out.fromNativeColor = nativeColor;
		out.fromAlpha = alpha;
		out.fromColorAtom = atom;
		out.fromColorHasFallback = color.hasFallback ? 1 : 0;
	} else {
		out.toNativeColor = nativeColor;
		out.toAlpha = alpha;
		out.toColorAtom = atom;
		out.toColorHasFallback = color.hasFallback ? 1 : 0;
	}
}

CssCompiledRadialGradient staticRadialGradientRef(StaticStyleRadialGradientRef gradient)
{
	CssCompiledRadialGradient out;
	applyStaticRadialGradientColorRef(out, gradient.from, true);
	applyStaticRadialGradientColorRef(out, gradient.to, false);
	int stop = gradient.stopPermille;
	if (stop <= 0) stop = 1;
	out.stopPermille = staticStopPermille(stop, 1000, 1000);
	out.cxPermille = static_cast<std::int16_t>(std::clamp(gradient.cxPermille, -32768, 32767));
	out.cyPermille = static_cast<std::int16_t>(std::clamp(gradient.cyPermille, -32768, 32767));
	out.rxPermille = static_cast<std::int16_t>(std::clamp(gradient.rxPermille, -32768, 32767));
	out.ryPermille = static_cast<std::int16_t>(std::clamp(gradient.ryPermille, -32768, 32767));
	return out;
}

void applyStaticBackgroundGridLine(CssCompiledBackground &background,
                                   StaticStyleBackgroundGridLine line,
                                   bool xAxis)
{
	if (!line.enabled) return;
	background.gridAxes |= xAxis ? 1 : 2;
	background.gridColor = staticNativeColor(line.color);
	background.gridAlpha = static_cast<std::uint8_t>(clampStaticCssColorChannel(line.color.a));
	if (xAxis) {
		background.gridLineX = cssLengthSpecForStatic(line.width);
		background.hasGridLineX = 1;
	} else {
		background.gridLineY = cssLengthSpecForStatic(line.width);
		background.hasGridLineY = 1;
	}
}

std::uint16_t storeStaticBackgroundCompiledValue(StaticStyleLinearGradient gradient,
                                                 StaticStyleLinearGradient overlayGradient,
                                                 bool hasOverlayGradient,
                                                 StaticStyleBackgroundGridLine gridX,
                                                 StaticStyleBackgroundGridLine gridY, bool imageOnly)
{
	auto &values = compiledCssValues();
	auto &backgrounds = compiledCssBackgrounds();
	if (values.size() >= kNoCompiledCssValue || backgrounds.size() >= kNoCompiledCssBackground)
		return kNoCompiledCssValue;

	CssCompiledBackground background;
	background.gradient = staticLinearGradient(gradient);
	background.hasGradient = 1;
	if (hasOverlayGradient) {
		background.overlayGradient = staticLinearGradient(overlayGradient);
		background.hasOverlayGradient = 1;
	}
	applyStaticBackgroundGridLine(background, gridX, true);
	applyStaticBackgroundGridLine(background, gridY, false);

	background.layerCount = 1 + background.hasOverlayGradient + background.hasRadialGradient + background.hasGridLineX + background.hasGridLineY;
	background.gradientLayer = background.layerCount-1;
	background.overlayLayer = 0;
	background.radialLayer = background.hasOverlayGradient ? 1 : 0;
	backgrounds.push_back(background);
	CssCompiledValue compiled;
	compiled.kind = CssCompiledKind::Background;
	compiled.declaration = imageOnly ? CssDeclarationId::BackgroundImage : CssDeclarationId::Background;
	compiled.values[0] = static_cast<std::int32_t>(backgrounds.size() - 1);
	values.push_back(compiled);
	return static_cast<std::uint16_t>(values.size() - 1);
}

std::uint16_t storeStaticBackgroundFullCompiledValue(StaticStyleLinearGradientRef gradient,
                                                     StaticStyleLinearGradientRef overlayGradient,
                                                     bool hasOverlayGradient,
                                                     StaticStyleRadialGradientRef radialGradient,
                                                     StaticStyleBackgroundGridLine gridX,
                                                     StaticStyleBackgroundGridLine gridY, bool imageOnly)
{
	auto &values = compiledCssValues();
	auto &backgrounds = compiledCssBackgrounds();
	if (values.size() >= kNoCompiledCssValue || backgrounds.size() >= kNoCompiledCssBackground)
		return kNoCompiledCssValue;

	CssCompiledBackground background;
	background.gradient = staticLinearGradientRef(gradient);
	background.hasGradient = 1;
	if (hasOverlayGradient) {
		background.overlayGradient = staticLinearGradientRef(overlayGradient);
		background.hasOverlayGradient = 1;
	}
	if (radialGradient.enabled) {
		background.radialGradient = staticRadialGradientRef(radialGradient);
		background.hasRadialGradient = 1;
	}
	applyStaticBackgroundGridLine(background, gridX, true);
	applyStaticBackgroundGridLine(background, gridY, false);

	background.layerCount = 1 + background.hasOverlayGradient + background.hasRadialGradient + background.hasGridLineX + background.hasGridLineY;
	background.gradientLayer = background.layerCount-1;
	background.overlayLayer = 0;
	background.radialLayer = background.hasOverlayGradient ? 1 : 0;
	backgrounds.push_back(background);
	CssCompiledValue compiled;
	compiled.kind = CssCompiledKind::Background;
	compiled.declaration = imageOnly ? CssDeclarationId::BackgroundImage : CssDeclarationId::Background;
	compiled.values[0] = static_cast<std::int32_t>(backgrounds.size() - 1);
	values.push_back(compiled);
	return static_cast<std::uint16_t>(values.size() - 1);
}

std::uint16_t storeStaticBackgroundSizeCompiledValue(StaticStyleLengthSpec stepX,
                                                     StaticStyleLengthSpec stepY)
{
	auto &list = compiledCssValues();
	if (list.size() >= kNoCompiledCssValue) return kNoCompiledCssValue;
	CssCompiledValue compiled;
	compiled.kind = CssCompiledKind::DirectProperty;
	compiled.declaration = CssDeclarationId::BackgroundSize;
	compiled.values[0] = static_cast<int>(Property::BackgroundSizeList);
	compiled.values[1] = storeBackgroundPlacementList({{cssLengthSpecForStatic(stepX), cssLengthSpecForStatic(stepY)}});
	list.push_back(compiled);
	return static_cast<std::uint16_t>(list.size() - 1);
}

std::uint16_t storeStaticCustomLengthCompiledValue(StaticStyleLengthSpec length)
{
	auto &list = compiledCssValues();
	if (list.size() >= kNoCompiledCssValue) return kNoCompiledCssValue;
	CssCompiledValue compiled;
	compiled.kind = CssCompiledKind::Length;
	compiled.declaration = CssDeclarationId::Custom;
	compiled.lengths[0] = cssLengthSpecForStatic(length);
	list.push_back(compiled);
	return static_cast<std::uint16_t>(list.size() - 1);
}

std::vector<CssCompiledBackground> &compiledCssBackgrounds()
{
	static std::vector<CssCompiledBackground> list;
	return list;
}

std::vector<std::vector<std::uint8_t>> &backgroundClipLists()
{
	static std::vector<std::vector<std::uint8_t>> lists;
	return lists;
}

#if GEA_CSS_BACKGROUND_BLEND
std::vector<std::vector<std::uint8_t>> &backgroundBlendLists()
{
	static std::vector<std::vector<std::uint8_t>> lists;
	return lists;
}
#endif

#if GEA_CSS_BORDER_IMAGE
std::vector<BorderImageSource> &borderImageSources()
{
	static std::vector<BorderImageSource> list;
	return list;
}

std::vector<BorderImageSides> &borderImageSideLists()
{
	static std::vector<BorderImageSides> list;
	return list;
}
#endif

void clearCompiledCssBackgrounds()
{
	compiledCssBackgrounds().clear();
	backgroundClipLists().clear();
#if GEA_CSS_BACKGROUND_BLEND
	backgroundBlendLists().clear();
#endif
#if GEA_CSS_BORDER_IMAGE
	borderImageSources().clear();
	borderImageSideLists().clear();
#endif
	backgroundPlacementLists().clear();
#if GEA_CSS_BACKGROUND_IMAGES
	backgroundImageLists().clear();
	for (const auto &[path, image] : backgroundUrlImages()) gea::framework::graphics::ImageStore::instance().release(image);
	backgroundUrlImages().clear();
#endif
}

std::vector<CssCompiledGridTemplate> &compiledCssGridTemplates()
{
	static std::vector<CssCompiledGridTemplate> list;
	return list;
}

void clearCompiledCssGridTemplates()
{
	compiledCssGridTemplates().clear();
}

std::vector<std::pair<CssLengthSpec, int>> &boxLengthExpressionCache()
{
	static std::vector<std::pair<CssLengthSpec, int>> cache;
	return cache;
}

std::vector<CssLengthExpression> &compiledCssLengthExpressions()
{
	static std::vector<CssLengthExpression> list;
	return list;
}

struct StaticLengthExpressionResolution {
	// Reuse ResolvedCssLength's two tail-padding bytes for cache bookkeeping.
	// All members remain direct loads; the cached value keeps its full precision.
	[[no_unique_address]] ResolvedCssLength value;
	std::uint8_t status = 0;  // 0 unknown, 1 dynamic, 2 cacheable
	std::uint8_t valid = 0;
};

struct DynamicLengthExpressionResolution {
#if GEA_EMBEDDED_UI_STATE_DYNAMIC_INIT
	[[no_unique_address]] ResolvedCssLength value;
	std::uint8_t axis;
	std::uint8_t valid;
	std::uint16_t handle;
	std::int16_t nodeId;
	int basis;

	// Runtime initialization keeps the nonzero sentinels out of .data (see
	// state_init.h); noinline stops the compiler folding them back in.
	__attribute__((noinline)) DynamicLengthExpressionResolution()
	{
		value = ResolvedCssLength{};
		handle = kNoCompiledCssLengthExpression;
		nodeId = -1;
		basis = 0;
		axis = 0;
		valid = 0;
	}
#else
	[[no_unique_address]] ResolvedCssLength value;
	std::uint8_t axis = 0;
	std::uint8_t valid = 0;
	std::uint16_t handle = kNoCompiledCssLengthExpression;
	std::int16_t nodeId = -1;
	int basis = 0;
#endif
};

constexpr std::uint8_t kDynamicLengthExpressionResolutionCacheSize = 64;

std::vector<StaticLengthExpressionResolution> &staticLengthExpressionResolutionCache()
{
	static std::vector<StaticLengthExpressionResolution> list;
	return list;
}

DynamicLengthExpressionResolution (&dynamicLengthExpressionResolutionCache())[kDynamicLengthExpressionResolutionCacheSize]
{
	static DynamicLengthExpressionResolution cache[kDynamicLengthExpressionResolutionCacheSize];
	return cache;
}

std::uint8_t &dynamicLengthExpressionResolutionCacheCursor()
{
	static std::uint8_t cursor = 0;
	return cursor;
}

void clearDynamicLengthExpressionResolutionCache()
{
	for (DynamicLengthExpressionResolution &entry : dynamicLengthExpressionResolutionCache())
		entry.valid = 0;
	dynamicLengthExpressionResolutionCacheCursor() = 0;
}

void clearStaticLengthExpressionResolutionCache()
{
	staticLengthExpressionResolutionCache().clear();
	clearDynamicLengthExpressionResolutionCache();
}

void clearCompiledCssLengthExpressions()
{
	compiledCssLengthExpressions().clear();
	boxLengthExpressionCache().clear();
	clearStaticLengthExpressionResolutionCache();
}

std::unordered_map<std::string, CssLengthSpec> &compiledCssLengthCache()
{
	static std::unordered_map<std::string, CssLengthSpec> cache;
	return cache;
}

void clearCompiledCssLengthCache()
{
	compiledCssLengthCache().clear();
}

std::unordered_map<std::string, CachedCssColor> &compiledCssColorCache()
{
	static std::unordered_map<std::string, CachedCssColor> cache;
	return cache;
}

void clearCompiledCssColorCache()
{
	compiledCssColorCache().clear();
}

bool compiledLinearGradientNeedsTextFallback(const CssCompiledLinearGradient &gradient)
{
	(void)gradient;
	return false;
}

bool compiledRadialGradientNeedsTextFallback(const CssCompiledRadialGradient &gradient)
{
	(void)gradient;
	return false;
}

bool compiledBackgroundNeedsTextFallback(const CssCompiledBackground &background)
{
	return compiledLinearGradientNeedsTextFallback(background.gradient) ||
	       (background.hasOverlayGradient &&
	        compiledLinearGradientNeedsTextFallback(background.overlayGradient)) ||
	       (background.hasRadialGradient &&
	        compiledRadialGradientNeedsTextFallback(background.radialGradient));
}

bool compiledCssValueCanSkipRuleText(std::uint16_t handle)
{
	const auto &values = compiledCssValues();
	if (handle >= values.size()) return false;
	const CssCompiledValue &compiled = values[handle];
	switch (compiled.kind) {
	case CssCompiledKind::None:
		return false;
	case CssCompiledKind::Background: {
		const auto &backgrounds = compiledCssBackgrounds();
		const std::uint16_t backgroundHandle = static_cast<std::uint16_t>(compiled.values[0]);
		if (backgroundHandle >= backgrounds.size()) return false;
		return !compiledBackgroundNeedsTextFallback(backgrounds[backgroundHandle]);
	}
	default:
		return true;
	}
}

bool compiledCssValueCanSkipKeyframeText(std::uint16_t handle)
{
	const auto &values = compiledCssValues();
	if (handle >= values.size()) return false;
	const CssCompiledValue &compiled = values[handle];
	switch (compiled.kind) {
	case CssCompiledKind::DirectProperty:
	case CssCompiledKind::Noop:
	case CssCompiledKind::Opacity:
	case CssCompiledKind::Transform:
	case CssCompiledKind::FilterBlur:
		return true;
	case CssCompiledKind::Rotate:
		return compiled.declaration == CssDeclarationId::Rotate;
	case CssCompiledKind::Scale:
		return compiled.declaration == CssDeclarationId::Scale;
	case CssCompiledKind::Color:
		return compiled.declaration == CssDeclarationId::Background ||
		       compiled.declaration == CssDeclarationId::BackgroundColor ||
		       compiled.declaration == CssDeclarationId::Color;
	case CssCompiledKind::ColorVar:
		return compiled.declaration == CssDeclarationId::Background ||
		       compiled.declaration == CssDeclarationId::BackgroundColor ||
		       compiled.declaration == CssDeclarationId::Color;
	case CssCompiledKind::Length:
	case CssCompiledKind::Size:
	case CssCompiledKind::PositionOffset:
		return compiled.declaration == CssDeclarationId::Width ||
		       compiled.declaration == CssDeclarationId::Height ||
		       compiled.declaration == CssDeclarationId::Left ||
		       compiled.declaration == CssDeclarationId::Top;
	default:
		return false;
	}
}

CssRule makeCssRule(CssRule::SelectorType selectorType,
                    CssRule::PseudoElement pseudoElement,
                    CssText selector,
                    CssText property,
	CssText value,
	CssText media)
{
	const CssDeclarationId declaration = classifyDeclaration(property);
	// Its physical property depends on the element, so it is applied from text.
	const char *name = property.c_str();
	const bool logical = (std::strstr(name, "inline") || std::strstr(name, "block") || std::strstr(name, "start") || std::strstr(name, "end")) &&
	                     physicalLogicalLonghand(name) != nullptr;
	const CssAtomId selectorAtom = selectorType == CssRule::SelectorType::Class ? atomForText(selector) : kInvalidCssAtom;
	const int16_t selectorTagId = selectorType == CssRule::SelectorType::Element ? internTag(selector.c_str()) : -1;
	const std::uint16_t selectorPlan = selectorType == CssRule::SelectorType::Selector ? compileSelectorPlan(selector) : kNoSelectorPlan;
	const CssAtomId propertyAtom = declaration == CssDeclarationId::Custom
	    ? atomForText(property)
	    : kInvalidCssAtom;
	const std::uint16_t compiledValue = declaration == CssDeclarationId::Custom
	    ? compileCustomPropertyValue(value)
	    : logical ? kNoCompiledCssValue : compileCssValue(declaration, value);
#if GEA_CSS_ANIMATIONS
	const std::uint16_t compiledAnimationSpec = declaration == CssDeclarationId::Animation
	    ? compileCssAnimationSpec(value)
	    : kNoCompiledCssAnimationSpec;
#endif
	const std::uint16_t mediaPlan = compileMediaConditionPlan(media);
#if defined(GEA_NATIVE_DEBUGGER) && GEA_NATIVE_DEBUGGER
	const bool keepValueText = true;
	const bool keepPropertyText = true;
#else
	const bool keepValueText =
	    declaration == CssDeclarationId::Custom ||
#if GEA_CSS_ANIMATIONS
	    (declaration == CssDeclarationId::Animation && compiledAnimationSpec == kNoCompiledCssAnimationSpec) ||
#endif
	    (declaration != CssDeclarationId::Animation &&
	     !compiledCssValueCanSkipRuleText(compiledValue));
	const bool keepPropertyText =
	    keepValueText &&
	    declaration != CssDeclarationId::Custom &&
	    declaration != CssDeclarationId::Animation;
#endif
	const std::uint16_t propertyText = keepPropertyText
	    ? storeCssRuleText(std::move(property))
	    : kNoCssRuleText;
	const std::uint16_t valueText = keepValueText
	    ? storeCssRuleText(std::move(value))
	    : kNoCssRuleText;
#if defined(GEA_NATIVE_DEBUGGER) && GEA_NATIVE_DEBUGGER
	const std::uint16_t mediaText = storeCssRuleText(std::move(media));
#else
	const std::uint16_t mediaText = mediaPlan == kNoMediaConditionPlan
	    ? storeCssRuleText(std::move(media))
	    : kNoCssRuleText;
#endif
	CssRule rule{selectorType, pseudoElement, rulePropertyKind(declaration), declaration, compiledValue,
#if GEA_CSS_ANIMATIONS
	             compiledAnimationSpec,
#endif
	             selectorAtom, propertyAtom, selectorTagId, selectorPlan, mediaPlan,
	             propertyText, valueText, mediaText};
	rule.logical = logical;
#if defined(GEA_NATIVE_DEBUGGER) && GEA_NATIVE_DEBUGGER
	rule.debuggerSelector = selector.str();
	if (selectorType == CssRule::SelectorType::Class) rule.debuggerSelector.insert(0, ".");
#endif
	return rule;
}

CssRule::SelectorType cssRuleSelectorTypeForStaticKind(StaticStyleSelectorKind kind)
{
	switch (kind) {
	case StaticStyleSelectorKind::Class: return CssRule::SelectorType::Class;
	case StaticStyleSelectorKind::Element: return CssRule::SelectorType::Element;
	case StaticStyleSelectorKind::Selector: return CssRule::SelectorType::Selector;
	}
	return CssRule::SelectorType::Selector;
}

CssDeclarationId declarationForStaticColorProperty(StaticStyleColorProperty property)
{
	switch (property) {
	case StaticStyleColorProperty::Color: return CssDeclarationId::Color;
	case StaticStyleColorProperty::Background: return CssDeclarationId::Background;
	case StaticStyleColorProperty::BackgroundColor: return CssDeclarationId::BackgroundColor;
	case StaticStyleColorProperty::ActiveBackground: return CssDeclarationId::ActiveBackgroundColor;
	case StaticStyleColorProperty::Border: return CssDeclarationId::BorderColor;
	case StaticStyleColorProperty::BorderTop: return CssDeclarationId::BorderTopColor;
	case StaticStyleColorProperty::BorderRight: return CssDeclarationId::BorderRightColor;
	case StaticStyleColorProperty::BorderBottom: return CssDeclarationId::BorderBottomColor;
	case StaticStyleColorProperty::BorderLeft: return CssDeclarationId::BorderLeftColor;
	}
	return CssDeclarationId::Color;
}

CssLengthUnit cssLengthUnitForStatic(StaticStyleLengthUnit unit)
{
	switch (unit) {
	case StaticStyleLengthUnit::Raw: return CssLengthUnit::Raw;
	case StaticStyleLengthUnit::Px: return CssLengthUnit::Px;
	case StaticStyleLengthUnit::Percent: return CssLengthUnit::Percent;
	case StaticStyleLengthUnit::Vw: return CssLengthUnit::Vw;
	case StaticStyleLengthUnit::Vh: return CssLengthUnit::Vh;
	case StaticStyleLengthUnit::Vmin: return CssLengthUnit::Vmin;
	case StaticStyleLengthUnit::Vmax: return CssLengthUnit::Vmax;
	case StaticStyleLengthUnit::Dvw: return CssLengthUnit::Dvw;
	case StaticStyleLengthUnit::Dvh: return CssLengthUnit::Dvh;
	case StaticStyleLengthUnit::Auto: return CssLengthUnit::Auto;
	case StaticStyleLengthUnit::Expression: return CssLengthUnit::Expression;
	}
	return CssLengthUnit::Invalid;
}

CssLengthSpec cssLengthSpecForStatic(StaticStyleLengthSpec spec)
{
	CssLengthSpec out;
	out.unit = cssLengthUnitForStatic(spec.unit);
	out.value = spec.value;
	return out;
}

CssLengthExpressionKind cssLengthExpressionKindForStatic(StaticStyleLengthExpressionKind kind)
{
	switch (kind) {
	case StaticStyleLengthExpressionKind::Add: return CssLengthExpressionKind::Add;
	case StaticStyleLengthExpressionKind::Subtract: return CssLengthExpressionKind::Subtract;
	case StaticStyleLengthExpressionKind::Multiply: return CssLengthExpressionKind::Multiply;
	case StaticStyleLengthExpressionKind::Divide: return CssLengthExpressionKind::Divide;
	case StaticStyleLengthExpressionKind::Min: return CssLengthExpressionKind::Min;
	case StaticStyleLengthExpressionKind::Max: return CssLengthExpressionKind::Max;
	case StaticStyleLengthExpressionKind::Clamp: return CssLengthExpressionKind::Clamp;
	case StaticStyleLengthExpressionKind::Var: return CssLengthExpressionKind::Var;
	}
	return CssLengthExpressionKind::Add;
}

CssDeclarationId declarationForStaticLengthProperty(StaticStyleLengthProperty property)
{
	switch (property) {
	case StaticStyleLengthProperty::Gap: return CssDeclarationId::Gap;
	case StaticStyleLengthProperty::Width: return CssDeclarationId::Width;
	case StaticStyleLengthProperty::Height: return CssDeclarationId::Height;
	case StaticStyleLengthProperty::MinWidth: return CssDeclarationId::MinWidth;
	case StaticStyleLengthProperty::MinHeight: return CssDeclarationId::MinHeight;
	case StaticStyleLengthProperty::MaxWidth: return CssDeclarationId::MaxWidth;
	case StaticStyleLengthProperty::MaxHeight: return CssDeclarationId::MaxHeight;
	case StaticStyleLengthProperty::FlexBasis: return CssDeclarationId::FlexBasis;
	case StaticStyleLengthProperty::PaddingTop: return CssDeclarationId::PaddingTop;
	case StaticStyleLengthProperty::PaddingRight: return CssDeclarationId::PaddingRight;
	case StaticStyleLengthProperty::PaddingBottom: return CssDeclarationId::PaddingBottom;
	case StaticStyleLengthProperty::PaddingLeft: return CssDeclarationId::PaddingLeft;
	case StaticStyleLengthProperty::MarginTop: return CssDeclarationId::MarginTop;
	case StaticStyleLengthProperty::MarginRight: return CssDeclarationId::MarginRight;
	case StaticStyleLengthProperty::MarginBottom: return CssDeclarationId::MarginBottom;
	case StaticStyleLengthProperty::MarginLeft: return CssDeclarationId::MarginLeft;
	case StaticStyleLengthProperty::BorderWidth: return CssDeclarationId::BorderWidth;
	case StaticStyleLengthProperty::BorderTopWidth: return CssDeclarationId::BorderTopWidth;
	case StaticStyleLengthProperty::BorderRightWidth: return CssDeclarationId::BorderRightWidth;
	case StaticStyleLengthProperty::BorderBottomWidth: return CssDeclarationId::BorderBottomWidth;
	case StaticStyleLengthProperty::BorderLeftWidth: return CssDeclarationId::BorderLeftWidth;
	case StaticStyleLengthProperty::FontSize: return CssDeclarationId::FontSize;
	case StaticStyleLengthProperty::Perspective: return CssDeclarationId::Perspective;
	case StaticStyleLengthProperty::MaskImage: return CssDeclarationId::MaskImage;
	case StaticStyleLengthProperty::Top: return CssDeclarationId::Top;
	case StaticStyleLengthProperty::Right: return CssDeclarationId::Right;
	case StaticStyleLengthProperty::Bottom: return CssDeclarationId::Bottom;
	case StaticStyleLengthProperty::Left: return CssDeclarationId::Left;
	}
	return CssDeclarationId::Unknown;
}

CssDeclarationId declarationForStaticBorderRadiusCorner(StaticStyleBorderRadiusCorner corner)
{
	switch (corner) {
	case StaticStyleBorderRadiusCorner::TopLeft: return CssDeclarationId::BorderTopLeftRadius;
	case StaticStyleBorderRadiusCorner::TopRight: return CssDeclarationId::BorderTopRightRadius;
	case StaticStyleBorderRadiusCorner::BottomRight: return CssDeclarationId::BorderBottomRightRadius;
	case StaticStyleBorderRadiusCorner::BottomLeft: return CssDeclarationId::BorderBottomLeftRadius;
	}
	return CssDeclarationId::Unknown;
}

CssCompiledKind compiledKindForStaticLengthProperty(StaticStyleLengthProperty property)
{
	switch (property) {
	case StaticStyleLengthProperty::Width:
	case StaticStyleLengthProperty::Height:
		return CssCompiledKind::Size;
	case StaticStyleLengthProperty::Top:
	case StaticStyleLengthProperty::Right:
	case StaticStyleLengthProperty::Bottom:
	case StaticStyleLengthProperty::Left:
		return CssCompiledKind::PositionOffset;
	case StaticStyleLengthProperty::FlexBasis:
		return CssCompiledKind::FlexBasis;
	default:
		return CssCompiledKind::Length;
	}
}

std::uint16_t storeStaticLengthCompiledValue(StaticStyleLengthProperty property,
                                             StaticStyleLengthSpec length)
{
	auto &list = compiledCssValues();
	if (list.size() >= kNoCompiledCssValue) return kNoCompiledCssValue;
	const CssDeclarationId declaration = declarationForStaticLengthProperty(property);
	const CssLengthUnit lengthUnit = cssLengthUnitForStatic(length.unit);
	if (declaration == CssDeclarationId::Unknown || lengthUnit == CssLengthUnit::Invalid)
		return kNoCompiledCssValue;
	CssCompiledValue compiled;
	compiled.kind = compiledKindForStaticLengthProperty(property);
	compiled.declaration = declaration;
	compiled.lengths[0] = cssLengthSpecForStatic(length);
	if (compiled.kind == CssCompiledKind::FlexBasis)
		compiled.aux = lengthUnit == CssLengthUnit::Auto ? 0 : 1;
	list.push_back(compiled);
	return static_cast<std::uint16_t>(list.size() - 1);
}

std::uint16_t storeStaticBorderRadiusCompiledValue(CssDeclarationId declaration,
                                                   StaticStyleLengthSpec topLeft,
                                                   StaticStyleLengthSpec topRight,
                                                   StaticStyleLengthSpec bottomRight,
                                                   StaticStyleLengthSpec bottomLeft)
{
	auto &list = compiledCssValues();
	if (list.size() >= kNoCompiledCssValue) return kNoCompiledCssValue;
	if (declaration == CssDeclarationId::Unknown) return kNoCompiledCssValue;
	if (cssLengthUnitForStatic(topLeft.unit) == CssLengthUnit::Invalid ||
	    cssLengthUnitForStatic(topRight.unit) == CssLengthUnit::Invalid ||
	    cssLengthUnitForStatic(bottomRight.unit) == CssLengthUnit::Invalid ||
	    cssLengthUnitForStatic(bottomLeft.unit) == CssLengthUnit::Invalid)
		return kNoCompiledCssValue;
	CssCompiledValue compiled;
	compiled.kind = CssCompiledKind::BorderRadius;
	compiled.declaration = declaration;
	compiled.lengths[0] = cssLengthSpecForStatic(topLeft);
	compiled.lengths[1] = cssLengthSpecForStatic(topRight);
	compiled.lengths[2] = cssLengthSpecForStatic(bottomRight);
	compiled.lengths[3] = cssLengthSpecForStatic(bottomLeft);
	list.push_back(compiled);
	return static_cast<std::uint16_t>(list.size() - 1);
}

std::uint16_t storeStaticLengthCompiledValue(StaticStyleLengthProperty property,
                                             StaticStyleLengthUnit unit,
                                             float value)
{
	return storeStaticLengthCompiledValue(property, StaticStyleLengthSpec{unit, value});
}

std::uint16_t storeStaticTransformCompiledValue(std::uint16_t flags,
                                                int rotateX,
                                                int rotateY,
                                                int rotateZ,
                                                StaticStyleLengthSpec translateX,
                                                StaticStyleLengthSpec translateY,
                                                StaticStyleLengthSpec translateZ,
                                                int scaleX,
                                                int scaleY,
                                                int scaleZ)
{
	auto &list = compiledCssValues();
	if (list.size() >= kNoCompiledCssValue) return kNoCompiledCssValue;
	CssCompiledValue compiled;
	compiled.kind = CssCompiledKind::Transform;
	compiled.declaration = CssDeclarationId::Transform;
	compiled.flags = flags;
	compiled.values[0] = rotateX;
	compiled.values[1] = rotateY;
	compiled.values[2] = rotateZ;
	compiled.lengths[0] = cssLengthSpecForStatic(translateX);
	compiled.lengths[1] = cssLengthSpecForStatic(translateY);
	compiled.lengths[2] = cssLengthSpecForStatic(translateZ);
	compiled.values[3] = scaleX;
	compiled.values[4] = scaleY;
	compiled.values[5] = scaleZ;
	list.push_back(compiled);
	return static_cast<std::uint16_t>(list.size() - 1);
}

std::uint16_t storeStaticFilterBlurCompiledValue(StaticStyleLengthSpec radius)
{
	auto &list = compiledCssValues();
	if (list.size() >= kNoCompiledCssValue) return kNoCompiledCssValue;
	CssCompiledValue compiled;
	compiled.kind = CssCompiledKind::FilterBlur;
	compiled.declaration = CssDeclarationId::Filter;
	compiled.aux = 1;
	compiled.lengths[0] = cssLengthSpecForStatic(radius);
	list.push_back(compiled);
	return static_cast<std::uint16_t>(list.size() - 1);
}

std::uint16_t storeStaticBoxShadowNoneCompiledValue()
{
	auto &list = compiledCssValues();
	if (list.size() >= kNoCompiledCssValue) return kNoCompiledCssValue;
	CssCompiledValue compiled;
	compiled.kind = CssCompiledKind::BoxShadow;
	compiled.declaration = CssDeclarationId::BoxShadow;
	compiled.aux = 0;
	list.push_back(compiled);
	return static_cast<std::uint16_t>(list.size() - 1);
}

CssDeclarationId declarationForStaticOriginProperty(StaticStyleOriginProperty property)
{
	switch (property) {
	case StaticStyleOriginProperty::TransformOrigin: return CssDeclarationId::TransformOrigin;
	case StaticStyleOriginProperty::PerspectiveOrigin: return CssDeclarationId::PerspectiveOrigin;
	}
	return CssDeclarationId::Unknown;
}

std::uint16_t storeStaticOriginCompiledValue(CssDeclarationId declaration, int xPermille, int yPermille)
{
	auto &list = compiledCssValues();
	if (list.size() >= kNoCompiledCssValue) return kNoCompiledCssValue;
	if (declaration == CssDeclarationId::Unknown) return kNoCompiledCssValue;
	CssCompiledValue compiled;
	compiled.kind = CssCompiledKind::OriginPair;
	compiled.declaration = declaration;
	compiled.values[0] = xPermille;
	compiled.values[1] = yPermille;
	list.push_back(compiled);
	return static_cast<std::uint16_t>(list.size() - 1);
}

CssDeclarationId declarationForStaticGridTemplateProperty(StaticStyleGridTemplateProperty property)
{
	switch (property) {
	case StaticStyleGridTemplateProperty::Columns: return CssDeclarationId::GridTemplateColumns;
	case StaticStyleGridTemplateProperty::Rows: return CssDeclarationId::GridTemplateRows;
	}
	return CssDeclarationId::Unknown;
}

std::uint16_t storeStaticGridTemplateCompiledValue(CssDeclarationId declaration,
                                                   std::initializer_list<StaticStyleGridTemplateTrack> tracks)
{
	auto &values = compiledCssValues();
	auto &grids = compiledCssGridTemplates();
	if (values.size() >= kNoCompiledCssValue || grids.size() >= kNoCompiledCssGridTemplate)
		return kNoCompiledCssValue;
	if (declaration == CssDeclarationId::Unknown) return kNoCompiledCssValue;

	CssCompiledGridTemplate grid;
	for (const StaticStyleGridTemplateTrack &staticTrack : tracks) {
		if (grid.count >= kMaxGridTracks) break;
		CssCompiledGridTrack track;
		track.type = static_cast<std::int8_t>(std::clamp(staticTrack.type, 0, 2));
		track.value = static_cast<std::int16_t>(std::clamp(staticTrack.value, -32768, 32767));
		track.length = cssLengthSpecForStatic(staticTrack.length);
		grid.tracks[grid.count++] = track;
	}

	grids.push_back(grid);
	CssCompiledValue compiled;
	compiled.kind = CssCompiledKind::GridTemplate;
	compiled.declaration = declaration;
	compiled.values[0] = static_cast<std::int32_t>(grids.size() - 1);
	values.push_back(compiled);
	return static_cast<std::uint16_t>(values.size() - 1);
}

CssRule makeStaticCompiledCssRule(StaticStyleSelectorKind selectorKind,
                                  const char *selector,
                                  CssRuleProperty propertyKind,
                                  CssDeclarationId declaration,
                                  std::uint16_t compiledValue,
                                  const char *media)
{
	const CssRule::SelectorType selectorType = cssRuleSelectorTypeForStaticKind(selectorKind);
	CssRule::PseudoElement pseudo = CssRule::PseudoElement::None;
	CssText selectorText = CssText::literal(selector);
	if (selectorType == CssRule::SelectorType::Selector) {
		const char *raw = selector ? selector : "";
		const SelectorTextSlice selectorSlice = selectorTextWithoutPseudo(raw, std::strlen(raw));
		pseudo = selectorSlice.pseudo;
		selectorText = CssText::view(selectorSlice.data, selectorSlice.length);
	}
	const CssAtomId selectorAtom = selectorType == CssRule::SelectorType::Class
	    ? atomForText(selectorText)
	    : kInvalidCssAtom;
	const int16_t selectorTagId = selectorType == CssRule::SelectorType::Element
	    ? internTag(selectorText.c_str())
	    : -1;
	const std::uint16_t selectorPlan = selectorType == CssRule::SelectorType::Selector
	    ? compileSelectorPlan(selectorText)
	    : kNoSelectorPlan;
	CssText mediaTextValue = CssText::literal(media);
	const std::uint16_t mediaPlan = compileMediaConditionPlan(mediaTextValue);
	const std::uint16_t storedMediaText = mediaPlan == kNoMediaConditionPlan
	    ? storeCssRuleText(std::move(mediaTextValue))
	    : kNoCssRuleText;
	CssRule rule{selectorType,
	             pseudo,
	             propertyKind,
	             declaration,
	             compiledValue,
#if GEA_CSS_ANIMATIONS
	             kNoCompiledCssAnimationSpec,
#endif
	             selectorAtom,
	             kInvalidCssAtom,
	             selectorTagId,
	             selectorPlan,
	             mediaPlan,
	             kNoCssRuleText,
	             kNoCssRuleText,
	             storedMediaText};
	return rule;
}

CssRule makeDirectPropertyCssRule(StaticStyleSelectorKind selectorKind,
                                  const char *selector,
                                  Property property,
                                  int value,
                                  const char *media)
{
	return makeStaticCompiledCssRule(selectorKind,
	                                 selector,
	                                 CssRuleProperty::Other,
	                                 CssDeclarationId::Ignored,
	                                 storeDirectPropertyCompiledValue(property, value),
	                                 media);
}

CssRule makeDirectPropertyGroupCssRule(StaticStyleSelectorKind selectorKind,
                                       const char *selector,
                                       std::initializer_list<StaticStylePropertyValue> properties,
                                       const char *media)
{
	return makeStaticCompiledCssRule(selectorKind,
	                                 selector,
	                                 CssRuleProperty::Other,
	                                 CssDeclarationId::Ignored,
	                                 storeDirectPropertyGroupCompiledValue(properties),
	                                 media);
}

CssRule makeStaticColorCssRule(StaticStyleSelectorKind selectorKind,
                               const char *selector,
                               StaticStyleColorProperty property,
                               int r,
                               int g,
                               int b,
                               int a,
                               const char *media)
{
	const CssDeclarationId declaration = declarationForStaticColorProperty(property);
	return makeStaticCompiledCssRule(selectorKind,
	                                 selector,
	                                 rulePropertyKind(declaration),
	                                 declaration,
	                                 storeStaticColorCompiledValue(declaration, r, g, b, a),
	                                 media);
}

CssRule makeStaticColorVarCssRule(StaticStyleSelectorKind selectorKind,
                                  const char *selector,
                                  StaticStyleColorProperty property,
                                  const char *name,
                                  bool hasFallback,
                                  int r,
                                  int g,
                                  int b,
                                  int a,
                                  const char *media)
{
	const CssDeclarationId declaration = declarationForStaticColorProperty(property);
	return makeStaticCompiledCssRule(selectorKind,
	                                 selector,
	                                 rulePropertyKind(declaration),
	                                 declaration,
	                                 storeStaticColorVarCompiledValue(declaration,
	                                                                  name,
	                                                                  hasFallback,
	                                                                  r,
	                                                                  g,
	                                                                  b,
	                                                                  a),
	                                 media);
}

CssRule makeStaticLengthCssRule(StaticStyleSelectorKind selectorKind,
                                const char *selector,
                                StaticStyleLengthProperty property,
                                StaticStyleLengthUnit unit,
                                float value,
                                const char *media)
{
	const CssDeclarationId declaration = declarationForStaticLengthProperty(property);
	return makeStaticCompiledCssRule(selectorKind,
	                                 selector,
	                                 rulePropertyKind(declaration),
	                                 declaration,
	                                 storeStaticLengthCompiledValue(property, unit, value),
	                                 media);
}

CssRule makeStaticLengthSpecCssRule(StaticStyleSelectorKind selectorKind,
                                    const char *selector,
                                    StaticStyleLengthProperty property,
                                    StaticStyleLengthSpec length,
                                    const char *media)
{
	const CssDeclarationId declaration = declarationForStaticLengthProperty(property);
	return makeStaticCompiledCssRule(selectorKind,
	                                 selector,
	                                 rulePropertyKind(declaration),
	                                 declaration,
	                                 storeStaticLengthCompiledValue(property, length),
	                                 media);
}

CssRule makeStaticFontFamilyCssRule(StaticStyleSelectorKind selectorKind,
                                    const char *selector,
                                    const char *family,
                                    const char *media)
{
	return makeStaticCompiledCssRule(selectorKind,
	                                 selector,
	                                 rulePropertyKind(CssDeclarationId::FontFamily),
	                                 CssDeclarationId::FontFamily,
	                                 storeStaticFontFamilyCompiledValue(family),
	                                 media);
}

CssRule makeStaticLineHeightCssRule(StaticStyleSelectorKind selectorKind,
                                    const char *selector,
                                    StaticStyleLineHeightKind kind,
                                    StaticStyleLengthSpec value,
                                    const char *media)
{
	return makeStaticCompiledCssRule(selectorKind,
	                                 selector,
	                                 rulePropertyKind(CssDeclarationId::LineHeight),
	                                 CssDeclarationId::LineHeight,
	                                 storeStaticLineHeightCompiledValue(kind, value),
	                                 media);
}

CssRule makeStaticFlexCssRule(StaticStyleSelectorKind selectorKind,
                              const char *selector,
                              int grow,
                              StaticStyleLengthSpec basis,
                              bool hasBasis,
                              const char *media)
{
	return makeStaticCompiledCssRule(selectorKind,
	                                 selector,
	                                 rulePropertyKind(CssDeclarationId::Flex),
	                                 CssDeclarationId::Flex,
	                                 storeStaticFlexCompiledValue(grow, basis, hasBasis),
	                                 media);
}

CssRule makeStaticBorderCssRule(StaticStyleSelectorKind selectorKind,
                                const char *selector,
                                StaticStyleLengthSpec width,
                                int r,
                                int g,
                                int b,
                                int a,
                                const char *media)
{
	return makeStaticCompiledCssRule(selectorKind,
	                                 selector,
	                                 rulePropertyKind(CssDeclarationId::Border),
	                                 CssDeclarationId::Border,
	                                 storeStaticBorderCompiledValue(width, r, g, b, a),
	                                 media);
}

CssRule makeStaticBorderRadiusCssRule(StaticStyleSelectorKind selectorKind,
                                      const char *selector,
                                      StaticStyleLengthSpec topLeft,
                                      StaticStyleLengthSpec topRight,
                                      StaticStyleLengthSpec bottomRight,
                                      StaticStyleLengthSpec bottomLeft,
                                      const char *media)
{
	return makeStaticCompiledCssRule(selectorKind,
	                                 selector,
	                                 rulePropertyKind(CssDeclarationId::BorderRadius),
	                                 CssDeclarationId::BorderRadius,
	                                 storeStaticBorderRadiusCompiledValue(CssDeclarationId::BorderRadius,
	                                                                      topLeft,
	                                                                      topRight,
	                                                                      bottomRight,
	                                                                      bottomLeft),
	                                 media);
}

CssRule makeStaticBorderRadiusCornerCssRule(StaticStyleSelectorKind selectorKind,
                                            const char *selector,
                                            StaticStyleBorderRadiusCorner corner,
                                            StaticStyleLengthSpec radius,
                                            const char *media)
{
	const CssDeclarationId declaration = declarationForStaticBorderRadiusCorner(corner);
	return makeStaticCompiledCssRule(selectorKind,
	                                 selector,
	                                 rulePropertyKind(declaration),
	                                 declaration,
	                                 storeStaticBorderRadiusCompiledValue(declaration,
	                                                                      radius,
	                                                                      radius,
	                                                                      radius,
	                                                                      radius),
	                                 media);
}

CssRule makeStaticFilterBlurCssRule(StaticStyleSelectorKind selectorKind,
                                    const char *selector,
                                    StaticStyleLengthSpec radius,
                                    const char *media)
{
	return makeStaticCompiledCssRule(selectorKind,
	                                 selector,
	                                 rulePropertyKind(CssDeclarationId::Filter),
	                                 CssDeclarationId::Filter,
	                                 storeStaticFilterBlurCompiledValue(radius),
	                                 media);
}

CssRule makeStaticBoxShadowNoneCssRule(StaticStyleSelectorKind selectorKind,
                                       const char *selector,
                                       const char *media)
{
	return makeStaticCompiledCssRule(selectorKind,
	                                 selector,
	                                 rulePropertyKind(CssDeclarationId::BoxShadow),
	                                 CssDeclarationId::BoxShadow,
	                                 storeStaticBoxShadowNoneCompiledValue(),
	                                 media);
}

CssRule makeStaticBackgroundCssRule(StaticStyleSelectorKind selectorKind,
                                    const char *selector,
                                    StaticStyleLinearGradient gradient,
                                    StaticStyleLinearGradient overlayGradient,
                                    bool hasOverlayGradient,
                                    StaticStyleBackgroundGridLine gridX,
                                    StaticStyleBackgroundGridLine gridY,
                                    const char *media, bool imageOnly)
{
	const auto declaration = imageOnly ? CssDeclarationId::BackgroundImage : CssDeclarationId::Background;
	return makeStaticCompiledCssRule(selectorKind,
	                                 selector,
	                                 rulePropertyKind(declaration),
	                                 declaration,
	                                 storeStaticBackgroundCompiledValue(gradient,
	                                                                    overlayGradient,
	                                                                    hasOverlayGradient,
	                                                                    gridX,
	                                                                    gridY, imageOnly),
	                                 media);
}

CssRule makeStaticBackgroundFullCssRule(StaticStyleSelectorKind selectorKind,
                                        const char *selector,
                                        StaticStyleLinearGradientRef gradient,
                                        StaticStyleLinearGradientRef overlayGradient,
                                        bool hasOverlayGradient,
                                        StaticStyleRadialGradientRef radialGradient,
                                        StaticStyleBackgroundGridLine gridX,
                                        StaticStyleBackgroundGridLine gridY,
                                        const char *media, bool imageOnly)
{
	const auto declaration = imageOnly ? CssDeclarationId::BackgroundImage : CssDeclarationId::Background;
	return makeStaticCompiledCssRule(selectorKind,
	                                 selector,
	                                 rulePropertyKind(declaration),
	                                 declaration,
	                                 storeStaticBackgroundFullCompiledValue(gradient,
	                                                                        overlayGradient,
	                                                                        hasOverlayGradient,
	                                                                        radialGradient,
	                                                                        gridX,
	                                                                        gridY, imageOnly),
	                                 media);
}

CssRule makeStaticBackgroundSizeCssRule(StaticStyleSelectorKind selectorKind,
                                        const char *selector,
                                        StaticStyleLengthSpec stepX,
                                        StaticStyleLengthSpec stepY,
                                        const char *media)
{
	return makeStaticCompiledCssRule(selectorKind,
	                                 selector,
	                                 rulePropertyKind(CssDeclarationId::BackgroundSize),
	                                 CssDeclarationId::BackgroundSize,
	                                 storeStaticBackgroundSizeCompiledValue(stepX, stepY),
	                                 media);
}

CssRule makeStaticCustomLengthCssRule(StaticStyleSelectorKind selectorKind,
                                      const char *selector,
                                      const char *name,
                                      StaticStyleLengthSpec length,
                                      const char *media)
{
	CssRule rule = makeStaticCompiledCssRule(selectorKind,
	                                        selector,
	                                        CssRuleProperty::Custom,
	                                        CssDeclarationId::Custom,
	                                        storeStaticCustomLengthCompiledValue(length),
	                                        media);
	rule.propertyAtom = internCssAtom(name ? name : "");
	return rule;
}

CssRule makeStaticCustomColorCssRule(StaticStyleSelectorKind selectorKind,
                                     const char *selector,
                                     const char *name,
                                     int r,
                                     int g,
                                     int b,
                                     int a,
                                     const char *media)
{
	CssRule rule = makeStaticCompiledCssRule(selectorKind,
	                                        selector,
	                                        CssRuleProperty::Custom,
	                                        CssDeclarationId::Custom,
	                                        storeStaticColorCompiledValue(CssDeclarationId::Custom, r, g, b, a),
	                                        media);
	rule.propertyAtom = internCssAtom(name ? name : "");
	return rule;
}

CssRule makeStaticTransformCssRule(StaticStyleSelectorKind selectorKind,
                                   const char *selector,
                                   std::uint16_t flags,
                                   int rotateX,
                                   int rotateY,
                                   int rotateZ,
                                   StaticStyleLengthSpec translateX,
                                   StaticStyleLengthSpec translateY,
                                   StaticStyleLengthSpec translateZ,
                                   int scaleX,
                                   int scaleY,
                                   int scaleZ,
                                   const char *media)
{
	return makeStaticCompiledCssRule(selectorKind,
	                                 selector,
	                                 rulePropertyKind(CssDeclarationId::Transform),
	                                 CssDeclarationId::Transform,
	                                 storeStaticTransformCompiledValue(flags,
	                                                                   rotateX,
	                                                                   rotateY,
	                                                                   rotateZ,
	                                                                   translateX,
	                                                                   translateY,
	                                                                   translateZ,
	                                                                   scaleX,
	                                                                   scaleY,
	                                                                   scaleZ),
	                                 media);
}

CssRule makeStaticOriginCssRule(StaticStyleSelectorKind selectorKind,
                                const char *selector,
                                StaticStyleOriginProperty property,
                                int xPermille,
                                int yPermille,
                                const char *media)
{
	const CssDeclarationId declaration = declarationForStaticOriginProperty(property);
	return makeStaticCompiledCssRule(selectorKind,
	                                 selector,
	                                 rulePropertyKind(declaration),
	                                 declaration,
	                                 storeStaticOriginCompiledValue(declaration, xPermille, yPermille),
	                                 media);
}

CssRule makeStaticGridTemplateCssRule(StaticStyleSelectorKind selectorKind,
                                      const char *selector,
                                      StaticStyleGridTemplateProperty property,
                                      std::initializer_list<StaticStyleGridTemplateTrack> tracks,
                                      const char *media)
{
	const CssDeclarationId declaration = declarationForStaticGridTemplateProperty(property);
	return makeStaticCompiledCssRule(selectorKind,
	                                 selector,
	                                 rulePropertyKind(declaration),
	                                 declaration,
	                                 storeStaticGridTemplateCompiledValue(declaration, tracks),
	                                 media);
}

CssKeyframeRule makeCssKeyframeRule(CssText name, int offsetPermille, CssText property, CssText value)
{
	const CssDeclarationId declaration = classifyDeclaration(property);
	const CssAtomId nameAtom = atomForText(name);
	const std::uint16_t compiledValue = compileCssValue(declaration, value);
	const std::uint16_t valueText = compiledCssValueCanSkipKeyframeText(compiledValue)
	    ? kNoCssRuleText
	    : storeCssRuleText(std::move(value));
	CssKeyframeRule rule{offsetPermille, nameAtom, rulePropertyKind(declaration),
	                     declaration, compiledValue, valueText};
	return rule;
}

CssKeyframeRule makeStaticCompiledKeyframeRule(const char *name,
                                               int offsetPermille,
                                               CssRuleProperty propertyKind,
                                               CssDeclarationId declaration,
                                               std::uint16_t compiledValue)
{
	return CssKeyframeRule{offsetPermille,
	                       internCssAtom(name ? name : ""),
	                       propertyKind,
	                       declaration,
	                       compiledValue,
	                       kNoCssRuleText};
}

CssKeyframeRule makeStaticPropertyKeyframeRule(const char *name,
                                               int offsetPermille,
                                               Property property,
                                               int value)
{
	return makeStaticCompiledKeyframeRule(name,
	                                      offsetPermille,
	                                      CssRuleProperty::Other,
	                                      CssDeclarationId::Ignored,
	                                      storeDirectPropertyCompiledValue(property, value));
}

CssKeyframeRule makeStaticColorKeyframeRule(const char *name,
                                            int offsetPermille,
                                            StaticStyleColorProperty property,
                                            int r,
                                            int g,
                                            int b,
                                            int a)
{
	const CssDeclarationId declaration = declarationForStaticColorProperty(property);
	return makeStaticCompiledKeyframeRule(name,
	                                      offsetPermille,
	                                      rulePropertyKind(declaration),
	                                      declaration,
	                                      storeStaticColorCompiledValue(declaration, r, g, b, a));
}

CssKeyframeRule makeStaticColorVarKeyframeRule(const char *name,
                                               int offsetPermille,
                                               StaticStyleColorProperty property,
                                               const char *varName,
                                               bool hasFallback,
                                               int r,
                                               int g,
                                               int b,
                                               int a)
{
	const CssDeclarationId declaration = declarationForStaticColorProperty(property);
	return makeStaticCompiledKeyframeRule(name,
	                                      offsetPermille,
	                                      rulePropertyKind(declaration),
	                                      declaration,
	                                      storeStaticColorVarCompiledValue(declaration,
	                                                                       varName,
	                                                                       hasFallback,
	                                                                       r,
	                                                                       g,
	                                                                       b,
	                                                                       a));
}

CssKeyframeRule makeStaticLengthKeyframeRule(const char *name,
                                             int offsetPermille,
                                             StaticStyleLengthProperty property,
                                             StaticStyleLengthSpec length)
{
	const CssDeclarationId declaration = declarationForStaticLengthProperty(property);
	return makeStaticCompiledKeyframeRule(name,
	                                      offsetPermille,
	                                      rulePropertyKind(declaration),
	                                      declaration,
	                                      storeStaticLengthCompiledValue(property, length));
}

CssKeyframeRule makeStaticFilterBlurKeyframeRule(const char *name,
                                                 int offsetPermille,
                                                 StaticStyleLengthSpec radius)
{
	return makeStaticCompiledKeyframeRule(name,
	                                      offsetPermille,
	                                      CssRuleProperty::Other,
	                                      CssDeclarationId::Filter,
	                                      storeStaticFilterBlurCompiledValue(radius));
}

CssKeyframeRule makeStaticTransformKeyframeRule(const char *name,
                                                int offsetPermille,
                                                std::uint16_t flags,
                                                int rotateX,
                                                int rotateY,
                                                int rotateZ,
                                                StaticStyleLengthSpec translateX,
                                                StaticStyleLengthSpec translateY,
                                                StaticStyleLengthSpec translateZ,
                                                int scaleX,
                                                int scaleY,
                                                int scaleZ)
{
	return CssKeyframeRule{offsetPermille,
	                       internCssAtom(name ? name : ""),
	                       rulePropertyKind(CssDeclarationId::Transform),
	                       CssDeclarationId::Transform,
	                       storeStaticTransformCompiledValue(flags,
	                                                        rotateX,
	                                                        rotateY,
	                                                        rotateZ,
	                                                        translateX,
	                                                        translateY,
	                                                        translateZ,
	                                                        scaleX,
	                                                        scaleY,
	                                                        scaleZ),
	                       kNoCssRuleText};
}

bool isCustomRuleProperty(const CssRule &rule)
{
	return rule.propertyKind == CssRuleProperty::Custom;
}

// Viewport dimensions are physical framebuffer pixels. CSS `vw`/`vh`
// resolve against those dimensions, while explicit CSS `px` lengths are
// logical pixels scaled by the device pixel ratio below. Unitless values
// remain physical pixels for compatibility with older embedded examples.
int g_viewport_width = 0;
int g_viewport_height = 0;
double g_device_pixel_ratio = 1.0;
// Physical-pixel height reserved at the bottom of the panel for a
// platform overlay drawn outside the document tree (e.g. the geaos
// home button). UI that wants to stay clear of that zone — the
// built-in virtual keyboard — reads this and offsets itself upward.
// Defaults to 0, so targets without such an overlay (ESP32) are
// unaffected.
int g_safe_area_inset_bottom = 0;

// The safe area (setSafeAreaInsets), in CSS px, and the custom properties
// env(safe-area-inset-*) reads it through: the last place a var() lookup
// looks, after the node and its ancestors, so a stylesheet's own
// --safe-area-inset-* still wins.
SafeAreaInsets g_safeAreaInsets;
#if GEA_CSS_CUSTOM_PROPERTIES
void setCustomPropertyValue(NodeCustomPropertyStore &store, CssAtomId name, const std::string &value);

// All four are 0px until a platform publishes its insets, so
// env(safe-area-inset-top) is a valid length everywhere.
NodeCustomPropertyStore &environmentProperties()
{
	static NodeCustomPropertyStore store;
	static const bool initialized = [] {
		for (const char *name : {"--safe-area-inset-top", "--safe-area-inset-right",
		                         "--safe-area-inset-bottom", "--safe-area-inset-left"})
			setCustomPropertyValue(store, internCssAtom(name), "0px");
		return true;
	}();
	(void)initialized;
	return store;
}
#endif

double sanitizedDevicePixelRatio(double value)
{
	return std::isfinite(value) && value > 0.0 ? value : 1.0;
}

int roundToInt(double value)
{
	if (!std::isfinite(value)) return 0;
	return static_cast<int>(std::round(value));
}

int snapBorderWidth(double devicePixels)
{
	if (!std::isfinite(devicePixels) || devicePixels <= 0.0) return 0;
	return static_cast<int>(std::max(1.0, std::floor(std::min(devicePixels, 32767.0))));
}

bool isBorderWidthDeclaration(CssDeclarationId declaration)
{
	return declaration == CssDeclarationId::BorderWidth ||
	       declaration == CssDeclarationId::BorderTopWidth ||
	       declaration == CssDeclarationId::BorderRightWidth ||
	       declaration == CssDeclarationId::BorderBottomWidth ||
	       declaration == CssDeclarationId::BorderLeftWidth;
}

int cssPixelLength(double value)
{
	return roundToInt(value * g_device_pixel_ratio);
}

int rawNumber(double value)
{
	return roundToInt(value);
}

std::string trimCssValue(const std::string &value)
{
	std::size_t start = 0;
	while (start < value.size() && static_cast<unsigned char>(value[start]) <= ' ') ++start;
	std::size_t end = value.size();
	while (end > start && static_cast<unsigned char>(value[end - 1]) <= ' ') --end;
	return value.substr(start, end - start);
}

bool isTrimmedCssValue(const std::string &value)
{
	return value.empty() ||
	       (static_cast<unsigned char>(value.front()) > ' ' &&
	        static_cast<unsigned char>(value.back()) > ' ');
}

std::string toLowerAscii(std::string value)
{
	for (char &c : value) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return value;
}

bool parseZIndex(const std::string &value, int &result)
{
	const auto text = toLowerAscii(trimCssValue(value));
	if (text == "auto" || text == "initial" || text == "unset") {
		result = kZIndexAuto;
		return true;
	}
	std::size_t i = !text.empty() && (text[0] == '+' || text[0] == '-') ? 1 : 0;
	if (i == text.size()) return false;
	for (; i < text.size(); ++i) if (text[i] < '0' || text[i] > '9') return false;
	result = static_cast<int>(std::clamp(std::strtod(text.c_str(), nullptr), -32768.0, 32767.0));
	return true;
}

bool startsWith(const std::string &value, const char *prefix)
{
	return value.rfind(prefix, 0) == 0;
}

std::string functionInner(const std::string &value, const char *name)
{
	const std::string text = trimCssValue(value);
	const std::string prefix = std::string(name) + "(";
	if (!startsWith(text, prefix.c_str()) || text.empty() || text.back() != ')') return std::string();
	return text.substr(prefix.size(), text.size() - prefix.size() - 1);
}

std::vector<std::string> splitTopLevel(const std::string &value, char delimiter)
{
	std::vector<std::string> out;
	std::size_t start = 0;
	int depth = 0;
	for (std::size_t i = 0; i < value.size(); ++i) {
		const char c = value[i];
		if (c == '(') depth++;
		else if (c == ')' && depth > 0) depth--;
		else if (c == delimiter && depth == 0) {
			out.push_back(trimCssValue(value.substr(start, i - start)));
			start = i + 1;
		}
	}
	out.push_back(trimCssValue(value.substr(start)));
	return out;
}

const NodeCustomProperty *lookupCustomPropertyEntry(int nodeId, CssAtomId name)
{
#if GEA_CSS_CUSTOM_PROPERTIES
	// Record the dependency against the node currently being recomputed (not nodeId:
	// pseudo-element resolution looks up from the pseudo node but the dependency
	// belongs to its owner, which is g_recordingNode). Record on every lookup, hit or
	// miss — a miss that later becomes a hit is also a dependency.
	recordCustomPropRef(name);
	if (name == kInvalidCssAtom) return nullptr;
	const NodeCustomProperty *cached = nullptr;
	if (g_customPropertyLookupCache.lookup(nodeId, name, cached)) return cached;
	auto &state = treeState();
	int visited[CustomPropertyLookupCache::kCapacity]{};
	std::uint8_t visitedCount = 0;
	auto rememberVisited = [&](int id) {
		if (visitedCount >= CustomPropertyLookupCache::kCapacity) return;
		visited[visitedCount++] = id;
	};
	auto storeVisited = [&](const NodeCustomProperty *entry) {
		for (std::uint8_t i = 0; i < visitedCount; ++i)
			g_customPropertyLookupCache.store(visited[i], name, entry);
	};
	for (int id = nodeId; id >= 0 && id < state.nodeCount; id = state.nodes[id].parent) {
		if (id != nodeId && g_customPropertyLookupCache.lookup(id, name, cached)) {
			storeVisited(cached);
			return cached;
		}
		rememberVisited(id);
		if (const NodeRareData *rd = rareDataFor(id)) {
			if (const auto *entry = rd->customProperties.getEntry(name)) {
				storeVisited(entry);
				return entry;
			}
		}
	}
	// No node defines it: the engine's environment (the safe area) may.
	const NodeCustomProperty *environment = environmentProperties().getEntry(name);
	storeVisited(environment);
	return environment;
#else
	(void)nodeId; (void)name;
#endif
	return nullptr;
}

const std::string *lookupCustomProperty(int nodeId, CssAtomId name)
{
	if (const NodeCustomProperty *entry = lookupCustomPropertyEntry(nodeId, name)) return entry->value.get();
	return nullptr;
}

const std::string *lookupCustomProperty(int nodeId, const std::string &name)
{
	return lookupCustomProperty(nodeId, internCssAtom(name));
}

std::string resolveCssVarsForNode(const std::string &rawValue, int nodeId, int depth = 0)
{
	if (depth > 8) return rawValue;
	// Common case: no var() reference. Skip the working-copy allocation and the
	// scan loop; just hand back the trimmed value.
	if (rawValue.find("var(") == std::string::npos) return trimCssValue(rawValue);
	std::string value = rawValue;
	std::size_t search = 0;
	while (true) {
		const std::size_t start = value.find("var(", search);
		if (start == std::string::npos) break;
		std::size_t i = start + 4;
		int parenDepth = 1;
		while (i < value.size() && parenDepth > 0) {
			if (value[i] == '(') parenDepth++;
			else if (value[i] == ')') parenDepth--;
			++i;
		}
		if (parenDepth != 0) break;
		const std::string inner = value.substr(start + 4, i - start - 5);
		const auto parts = splitTopLevel(inner, ',');
		std::string replacement;
		if (!parts.empty()) {
			const std::string name = trimCssValue(parts[0]);
			if (const auto *resolved = lookupCustomProperty(nodeId, name)) {
				replacement = resolveCssVarsForNode(*resolved, nodeId, depth + 1);
			} else if (parts.size() > 1) {
				replacement = resolveCssVarsForNode(parts[1], nodeId, depth + 1);
			}
		}
		value.replace(start, i - start, replacement);
		search = start + replacement.size();
	}
	return trimCssValue(value);
}

std::string resolveCssVarsForNode(const CssText &rawValue, int nodeId, int depth = 0)
{
	if (depth > 8) return rawValue.trimmedStr();
	if (!rawValue.hasVarReference()) return rawValue.trimmedStr();
	return resolveCssVarsForNode(rawValue.str(), nodeId, depth);
}

int g_boxPercentageBasis = -1;

int percentBasisForNode(int nodeId, LengthAxis axis)
{
	if (g_boxPercentageBasis >= 0) return g_boxPercentageBasis;
	auto &state = treeState();
	int parent = nodeId >= 0 && nodeId < state.nodeCount ? state.nodes[nodeId].parent : -1;
	if (parent >= 0 && parent < state.nodeCount) {
		const auto &p = state.nodes[parent];
		const int padding = boxInsets(p.computedStyle(), axis != LengthAxis::Vertical);
		auto contentBasis = [padding](int value) {
			value -= padding;
			return value < 0 ? 0 : value;
		};
		if (axis == LengthAxis::Vertical) {
			if (p.layout.height > 0) return contentBasis(p.layout.height);
			if (p.computedStyle().height != kUnset) return p.computedStyle().box_sizing == 0 ? p.computedStyle().height : contentBasis(p.computedStyle().height);
		} else {
			if (p.layout.width > 0) return contentBasis(p.layout.width);
			if (p.computedStyle().width != kUnset) return p.computedStyle().box_sizing == 0 ? p.computedStyle().width : contentBasis(p.computedStyle().width);
		}
	}
	return axis == LengthAxis::Vertical ? g_viewport_height : g_viewport_width;
}

int currentFontSizeForNode(int nodeId);
const CssLengthSpec *cachedCompiledCssLengthSpec(const std::string &raw);
int resolveCompiledLengthForNode(const CssLengthSpec &length, int nodeId, LengthAxis axis, int depth);

int resolveFontSizeLength(const CssLengthSpec &length, int nodeId);
int g_fontSizeBasisNode = -1;
int g_lineHeightBasisNode = -1;
struct LineHeightBasisScope {
	int previous;
	explicit LineHeightBasisScope(int node) : previous(g_lineHeightBasisNode) { g_lineHeightBasisNode = node; }
	~LineHeightBasisScope() { g_lineHeightBasisNode = previous; }
};

int fontMetricBasisNode(int nodeId)
{
	const auto &state = treeState();
	return g_fontSizeBasisNode >= 0 && g_fontSizeBasisNode < state.nodeCount
	    ? state.nodes[g_fontSizeBasisNode].parent : nodeId;
}

int rootFontSizeForNode(int nodeId)
{
	const auto &state = treeState();
	int root = nodeId;
	while (root >= 0 && root < state.nodeCount && state.nodes[root].parent >= 0) root = state.nodes[root].parent;
	return currentFontSizeForNode(root == g_fontSizeBasisNode ? -1 : root);
}

int lineHeightForLength(int nodeId, bool rootRelative)
{
	const auto &state = treeState();
	int basis = nodeId;
	if (rootRelative) {
		while (basis >= 0 && basis < state.nodeCount && state.nodes[basis].parent >= 0)
			basis = state.nodes[basis].parent;
	}
	// Self-referential font-size/line-height units use parent metrics. A root
	// self-reference (or an element-free query) uses initial font metrics.
	if (basis >= 0 && basis < state.nodeCount &&
	    (basis == g_fontSizeBasisNode || basis == g_lineHeightBasisNode)) basis = state.nodes[basis].parent;
	if (basis >= 0 && basis < state.nodeCount) {
		const auto &style = state.nodes[basis].computedStyle();
		if (style.line_height != 0) return usedLineHeight(style.line_height, 0);
		return TextRenderer::measureHeight(" ", style.font_id, currentFontSizeForNode(basis));
	}
	return TextRenderer::measureHeight(" ", gea::framework::graphics::FontRegistry::familyId("serif"),
	                                   currentFontSizeForNode(-1));
}

int zeroAdvanceForNode(int nodeId)
{
	const auto &state = treeState();
	nodeId = fontMetricBasisNode(nodeId);
	const int fontId = nodeId >= 0 && nodeId < state.nodeCount ? state.nodes[nodeId].computedStyle().font_id : -1;
	return TextRenderer::measureWidth("0", fontId, currentFontSizeForNode(nodeId));
}

int parseLengthForNode(const std::string &rawValue, int nodeId, LengthAxis axis);
std::vector<std::string> splitWords(const std::string &value);

int containmentValue(const std::string &value)
{
	const auto lower = toLowerAscii(trimCssValue(value));
	if (lower == "none" || lower == "initial" || lower == "unset") return 0;
	if (lower == "strict") return 1 | 4 | 8 | 16;
	if (lower == "content") return 4 | 8 | 16;
	int flags = 0;
	for (const auto &word : splitWords(lower)) {
		const int flag = word == "size" ? 1 : word == "inline-size" ? 2 :
		    word == "layout" ? 4 : word == "style" ? 8 : word == "paint" ? 16 : 0;
		if (!flag || (flags & flag)) return -1;
		flags |= flag;
	}
	return !flags || (flags & 3) == 3 ? -1 : flags;
}
std::vector<std::string> splitFunctionAwareWords(const std::string &value);
int parseOriginPart(const std::string &part, int fallback);

// The operator a calc() sum or product splits at, following CSS precedence: the
// last top-level + or - (sums are left-associative), else the last * or /.
// A + or - is binary only after an operand, not as a number's sign or exponent.
std::size_t calcOperatorSplit(const std::string &text)
{
	for (const char *ops : {"+-", "*/"}) {
		int depth = 0;
		std::size_t split = std::string::npos;
		for (std::size_t i = 0; i < text.size(); ++i) {
			const char c = text[i];
			if (c == '(') depth++;
			else if (c == ')' && depth > 0) depth--;
			else if (depth == 0 && i > 0 && std::strchr(ops, c)) {
				std::size_t p = i;
				while (p > 0 && text[p - 1] == ' ') --p;
				if (p == 0) continue;
				const char previous = text[p - 1];
				if (ops[0] == '+' && (std::strchr("+-*/(", previous) ||
				    (p == i && (previous == 'e' || previous == 'E') && p >= 2 && std::isdigit(static_cast<unsigned char>(text[p - 2]))))) continue;
				split = i;
			}
		}
		if (split != std::string::npos) return split;
	}
	return std::string::npos;
}

bool calcNumber(const std::string &raw, double &out)
{
	const std::string text = trimCssValue(raw);
	char *end = nullptr;
	out = std::strtod(text.c_str(), &end);
	return !text.empty() && end && *end == '\0';
}

int parseCalcExpression(const std::string &expr, int nodeId, LengthAxis axis)
{
	const std::string text = trimCssValue(expr);
	const std::size_t split = calcOperatorSplit(text);
	if (split == std::string::npos) {
		if (text.size() > 1 && text.front() == '(' && text.back() == ')') return parseCalcExpression(text.substr(1, text.size() - 2), nodeId, axis);
		return parseLengthForNode(text, nodeId, axis);
	}
	const char op = text[split];
	const std::string left = text.substr(0, split), right = text.substr(split + 1);
	if (op == '+' || op == '-') {
		const int a = parseCalcExpression(left, nodeId, axis), b = parseCalcExpression(right, nodeId, axis);
		return op == '+' ? a + b : a - b;
	}
	double scalar = 0.0;
	if (op == '*' && calcNumber(left, scalar)) return roundToInt(static_cast<double>(parseCalcExpression(right, nodeId, axis)) * scalar);
	scalar = std::strtod(right.c_str(), nullptr);
	const int length = parseCalcExpression(left, nodeId, axis);
	if (op == '/') return scalar == 0.0 ? 0 : roundToInt(static_cast<double>(length) / scalar);
	return roundToInt(static_cast<double>(length) * scalar);
}

int parseLengthForNode(const std::string &rawValue, int nodeId, LengthAxis axis)
{
#if GEA_RECPROF
	g_profLenCalls++;
	const int64_t _lt = recNow();
	struct LenTimer { int64_t s; ~LenTimer() { g_profLenUs += recNow() - s; } } _lenTimer{_lt};
#endif
	// Fast path: a plain number/length (NOT a var()/calc()/min()/max()/clamp()
	// function) parses without the trimmed + lowercased std::string temporaries the
	// general path below allocates. Functions start with a letter; numeric lengths
	// start with a digit, sign, or dot — so the cheap first-char test routes them.
	// This is the hot case during a full style recompute (px/%/vw values).
	{
		std::size_t b = 0, e = rawValue.size();
		while (b < e && static_cast<unsigned char>(rawValue[b]) <= ' ') ++b;
		while (e > b && static_cast<unsigned char>(rawValue[e - 1]) <= ' ') --e;
		if (b >= e) return 0;
		const char c0 = rawValue[b];
		const bool maybeFunction = (c0 >= 'A' && c0 <= 'Z') || (c0 >= 'a' && c0 <= 'z');
		if (!maybeFunction) {
			char *end = nullptr;
			const double v = std::strtod(rawValue.c_str() + b, &end);
			if (end) {
				while (*end == ' ') ++end;
				if (*end == '\0') return rawNumber(v);
				if (end[0] == 'p' && end[1] == 'x') return cssPixelLength(v);
				if ((end[0] == 'c' || end[0] == 'C') && (end[1] == 'h' || end[1] == 'H') && trimCssValue(end + 2).empty()) return roundToInt(v * zeroAdvanceForNode(nodeId));
				if ((end[0] == 'e' || end[0] == 'E') && toLowerAscii(trimCssValue(end)) == "em") return roundToInt(v * currentFontSizeForNode(fontMetricBasisNode(nodeId)));
				if ((end[0] == 'r' || end[0] == 'R') && toLowerAscii(trimCssValue(end)) == "rem") return roundToInt(v * rootFontSizeForNode(nodeId));
				if ((end[0] == 'l' || end[0] == 'L') && toLowerAscii(trimCssValue(end)) == "lh") return roundToInt(v * lineHeightForLength(nodeId, false));
				if ((end[0] == 'r' || end[0] == 'R') && toLowerAscii(trimCssValue(end)) == "rlh") return roundToInt(v * lineHeightForLength(nodeId, true));
				if (end[0] == '%') {
					const int basis = percentBasisForNode(nodeId, axis);
					return roundToInt(v * basis / 100.0);
				}
				if (end[0] == 'v' && end[1] == 'm' && end[2] == 'i' && end[3] == 'n' && g_viewport_width > 0 && g_viewport_height > 0) return roundToInt(v * std::min(g_viewport_width, g_viewport_height) / 100.0);
				if (end[0] == 'v' && end[1] == 'm' && end[2] == 'a' && end[3] == 'x' && g_viewport_width > 0 && g_viewport_height > 0) return roundToInt(v * std::max(g_viewport_width, g_viewport_height) / 100.0);
				if (end[0] == 'v' && end[1] == 'w' && g_viewport_width > 0) return roundToInt(v * g_viewport_width / 100.0);
				if (end[0] == 'v' && end[1] == 'h' && g_viewport_height > 0) return roundToInt(v * g_viewport_height / 100.0);
				if (end[0] == 'd' && end[1] == 'v' && end[2] == 'w' && g_viewport_width > 0) return roundToInt(v * g_viewport_width / 100.0);
				if (end[0] == 'd' && end[1] == 'v' && end[2] == 'h' && g_viewport_height > 0) return roundToInt(v * g_viewport_height / 100.0);
			}
			return rawNumber(v);
		}
	}
	const std::string value = trimCssValue(rawValue);
	if (value.empty()) return 0;
	const std::string lower = toLowerAscii(value);
	// Inline expressions and class declarations must use the same fractional
	// evaluator. The numeric fast path above still avoids expression allocation.
	if (const CssLengthSpec *compiled = cachedCompiledCssLengthSpec(value))
		return resolveCompiledLengthForNode(*compiled, nodeId, axis, 0);

	if (startsWith(lower, "var(")) {
		const auto inner = splitTopLevel(functionInner(value, "var"), ',');
		if (!inner.empty()) {
			if (const auto *resolved = lookupCustomProperty(nodeId, trimCssValue(inner[0])))
				return parseLengthForNode(*resolved, nodeId, axis);
			if (inner.size() > 1) return parseLengthForNode(inner[1], nodeId, axis);
		}
		return 0;
	}
	if (startsWith(lower, "calc(")) return parseCalcExpression(functionInner(value, "calc"), nodeId, axis);
	if (startsWith(lower, "min(") || startsWith(lower, "max(")) {
		const bool isMin = startsWith(lower, "min(");
		const auto parts = splitTopLevel(functionInner(value, isMin ? "min" : "max"), ',');
		if (parts.empty()) return 0;
		int result = parseLengthForNode(parts[0], nodeId, axis);
		for (std::size_t i = 1; i < parts.size(); ++i) {
			const int next = parseLengthForNode(parts[i], nodeId, axis);
			result = isMin ? std::min(result, next) : std::max(result, next);
		}
		return result;
	}
	if (startsWith(lower, "clamp(")) {
		const auto parts = splitTopLevel(functionInner(value, "clamp"), ',');
		if (parts.size() < 3) return parts.empty() ? 0 : parseLengthForNode(parts[0], nodeId, axis);
		const int minValue = parseLengthForNode(parts[0], nodeId, axis);
		const int preferred = parseLengthForNode(parts[1], nodeId, axis);
		const int maxValue = parseLengthForNode(parts[2], nodeId, axis);
		return std::max(minValue, std::min(preferred, maxValue));
	}
	char *end = nullptr;
	double v = std::strtod(value.c_str(), &end);
	if (end) {
		while (*end == ' ') ++end;
		if (*end == '\0') return rawNumber(v);
		if (end[0] == 'p' && end[1] == 'x') return cssPixelLength(v);
		if ((end[0] == 'c' || end[0] == 'C') && (end[1] == 'h' || end[1] == 'H') && trimCssValue(end + 2).empty()) return roundToInt(v * zeroAdvanceForNode(nodeId));
		if (end[0] == '%') {
			const int basis = percentBasisForNode(nodeId, axis);
			return roundToInt(v * basis / 100.0);
		}
		if (end[0] == 'v' && end[1] == 'm' && end[2] == 'i' && end[3] == 'n' && g_viewport_width > 0 && g_viewport_height > 0) {
			return roundToInt(v * std::min(g_viewport_width, g_viewport_height) / 100.0);
		}
		if (end[0] == 'v' && end[1] == 'm' && end[2] == 'a' && end[3] == 'x' && g_viewport_width > 0 && g_viewport_height > 0) {
			return roundToInt(v * std::max(g_viewport_width, g_viewport_height) / 100.0);
		}
		if (end[0] == 'v' && end[1] == 'w' && g_viewport_width > 0) {
			return roundToInt(v * g_viewport_width / 100.0);
		}
		if (end[0] == 'v' && end[1] == 'h' && g_viewport_height > 0) {
			return roundToInt(v * g_viewport_height / 100.0);
		}
		if (end[0] == 'd' && end[1] == 'v' && end[2] == 'w' && g_viewport_width > 0) {
			return roundToInt(v * g_viewport_width / 100.0);
		}
		if (end[0] == 'd' && end[1] == 'v' && end[2] == 'h' && g_viewport_height > 0) {
			return roundToInt(v * g_viewport_height / 100.0);
		}
	}
	return rawNumber(v);
}

int parseRightFadeMaskWidth(const std::string &rawValue, int nodeId)
{
	const std::string value = trimCssValue(rawValue);
	const std::string lower = toLowerAscii(value);
	if (lower.empty() || lower == "none") return 0;
	if (lower.find("linear-gradient") == std::string::npos ||
	    lower.find("to right") == std::string::npos ||
	    lower.find("transparent") == std::string::npos) {
		return 0;
	}

	const std::size_t calcStart = lower.find("calc(");
	if (calcStart == std::string::npos) return 0;
	const std::size_t innerStart = calcStart + 5;
	int depth = 1;
	std::size_t end = innerStart;
	for (; end < value.size(); ++end) {
		if (value[end] == '(') depth++;
		else if (value[end] == ')') {
			if (--depth == 0) break;
		}
	}
	if (end <= innerStart || end >= value.size()) return 0;

	const std::string inner = trimCssValue(value.substr(innerStart, end - innerStart));
	const std::string innerLower = toLowerAscii(inner);
	if (innerLower.rfind("100%", 0) != 0) return 0;
	depth = 0;
	for (std::size_t i = 0; i < inner.size(); ++i) {
		const char c = inner[i];
		if (c == '(') depth++;
		else if (c == ')' && depth > 0) depth--;
		else if (c == '-' && depth == 0) {
			return std::max(0, parseLengthForNode(inner.substr(i + 1), nodeId, LengthAxis::Horizontal));
		}
	}
	return 0;
}

int parseLength(const std::string &value)
{
	return parseLengthForNode(value, -1, LengthAxis::None);
}

int currentFontSizeForNode(int nodeId)
{
	auto &state = treeState();
	if (nodeId >= 0 && nodeId < state.nodeCount && state.nodes[nodeId].computedStyle().font_size > 0)
		return state.nodes[nodeId].computedStyle().font_size;
	return cssPixelLength(16.0);
}

int parseLineHeightForNode(const std::string &rawValue, int nodeId)
{
	LineHeightBasisScope basisScope(nodeId);
	const std::string value = trimCssValue(rawValue);
	if (value.empty()) return 0;
	const std::string lower = toLowerAscii(value);
	if (lower == "normal") return 0;
	if (startsWith(lower, "var(")) {
		const auto inner = splitTopLevel(functionInner(value, "var"), ',');
		if (!inner.empty()) {
			if (const auto *resolved = lookupCustomProperty(nodeId, trimCssValue(inner[0])))
				return parseLineHeightForNode(*resolved, nodeId);
			if (inner.size() > 1) return parseLineHeightForNode(inner[1], nodeId);
		}
		return 0;
	}

	char *end = nullptr;
	const double scalar = std::strtod(value.c_str(), &end);
	if (end) {
		while (*end == ' ') ++end;
		if (*end == '\0') return storedLineHeight(roundToInt(static_cast<double>(currentFontSizeForNode(nodeId)) * scalar));
		if (end[0] == '%') return storedLineHeight(roundToInt(static_cast<double>(currentFontSizeForNode(nodeId)) * scalar / 100.0));
		const std::string unit = toLowerAscii(trimCssValue(end));
		if (unit == "em") return storedLineHeight(roundToInt(currentFontSizeForNode(nodeId) * scalar));
		if (unit == "rem") {
			int root = nodeId;
			const auto &state = treeState();
			while (root >= 0 && root < state.nodeCount && state.nodes[root].parent >= 0) root = state.nodes[root].parent;
			return storedLineHeight(roundToInt(currentFontSizeForNode(root) * scalar));
		}
		if (unit == "pt") return storedLineHeight(cssPixelLength(scalar * 4.0 / 3.0));
	}
	return parseLengthForNode(value, nodeId, LengthAxis::Vertical);
}

std::string primaryFontFamily(const std::string &value)
{
	std::string text = trimCssValue(value);
	if (text.empty()) return text;
	const char quote = text[0];
	if (quote == '\'' || quote == '"') {
		const std::size_t end = text.find(quote, 1);
		return end == std::string::npos ? std::string() : text.substr(1, end - 1);
	}
	const std::size_t comma = text.find(',');
	if (comma != std::string::npos) text = text.substr(0, comma);
	return trimCssValue(text);
}

int fontFamilyValue(const std::string &value)
{
	for (const auto &entry : splitTopLevel(value, ',')) {
		const auto family = primaryFontFamily(entry);
		const int id = gea::framework::graphics::FontRegistry::familyId(family.c_str());
		if (id >= 0) return id;
	}
	return gea::framework::graphics::FontRegistry::familyId("serif");
}

struct ParsedFontShorthand {
	std::string size, lineHeight = "normal", family;
	int weight = 400;
};

bool parseFontShorthand(const std::string &value, ParsedFontShorthand &font)
{
	std::size_t cursor = 0;
	auto skipSpace = [&] { while (cursor < value.size() && static_cast<unsigned char>(value[cursor]) <= ' ') ++cursor; };
	auto word = [&] {
		skipSpace();
		const auto start = cursor;
		int depth = 0;
		while (cursor < value.size()) {
			const char c = value[cursor];
			if (depth == 0 && (c == '/' || static_cast<unsigned char>(c) <= ' ')) break;
			if (c == '(') ++depth;
			if (c == ')') --depth;
			++cursor;
		}
		return value.substr(start, cursor - start);
	};
	bool weightSeen = false;
	for (;;) {
		const auto token = word();
		if (token.empty()) return false;
		if (token == "normal") continue;
		char *end = nullptr;
		const double number = std::strtod(token.c_str(), &end);
		const bool numeric = end != token.c_str() && std::isfinite(number);
		if (token == "bold" || (numeric && *end == '\0' && number >= 100 && number <= 900 && std::fmod(number, 100) == 0)) {
			if (weightSeen) return false;
			font.weight = token == "bold" ? 700 : static_cast<int>(number);
			weightSeen = true;
			continue;
		}
		// Other face variants and system-font keywords have no native face
		// representation yet. Reject the whole declaration rather than apply
		// an incomplete size/family with a silently different face.
		const std::string unit = numeric ? std::string(end) : std::string();
		if (!numeric || number < 0 || !(unit == "px" || unit == "pt" || unit == "em" || unit == "rem" || unit == "ch" || unit == "lh" || unit == "rlh" || unit == "%" || (unit.empty() && number == 0))) return false;
		font.size = token;
		break;
	}
	skipSpace();
	if (cursor < value.size() && value[cursor] == '/') {
		++cursor;
		font.lineHeight = word();
		if (font.lineHeight.empty()) return false;
		if (font.lineHeight != "normal") {
			char *end = nullptr;
			const double number = std::strtod(font.lineHeight.c_str(), &end);
			if (end == font.lineHeight.c_str() || !std::isfinite(number) || number < 0) return false;
			const std::string unit(end);
			if (!(unit.empty() || unit == "px" || unit == "pt" || unit == "em" || unit == "rem" || unit == "ch" || unit == "lh" || unit == "rlh" || unit == "%")) return false;
		}
	}
	skipSpace();
	font.family = value.substr(cursor);
	return !font.family.empty() && font.family.find('/') == std::string::npos;
}

int fontSizeValue(const std::string &value, int nodeId)
{
	if (const CssLengthSpec *length = cachedCompiledCssLengthSpec(value))
		return resolveFontSizeLength(*length, nodeId);
	char *end = nullptr;
	const double number = std::strtod(value.c_str(), &end);
	const auto &state = treeState();
	const int parent = nodeId >= 0 && nodeId < state.nodeCount ? state.nodes[nodeId].parent : -1;
	if (end != value.c_str() && end) {
		const std::string unit = toLowerAscii(trimCssValue(end));
		if (unit == "%" || unit == "em") return roundToInt(number * currentFontSizeForNode(parent) / (unit == "%" ? 100.0 : 1.0));
		if (unit == "ch") return roundToInt(number * zeroAdvanceForNode(parent));
		if (unit == "rem") {
			int root = nodeId;
			while (root >= 0 && state.nodes[root].parent >= 0) root = state.nodes[root].parent;
			return roundToInt(number * (root == nodeId ? cssPixelLength(16) : currentFontSizeForNode(root)));
		}
		if (unit == "pt") return cssPixelLength(number * 4.0 / 3.0);
	}
	return parseLengthForNode(value, nodeId, LengthAxis::Vertical);
}

int fontStretchValue(const std::string &value)
{
	const std::string token = toLowerAscii(trimCssValue(value));
	if (token == "normal") return 1000;
	if (token == "ultra-condensed") return 500;
	if (token == "extra-condensed") return 625;
	if (token == "condensed") return 750;
	if (token == "semi-condensed") return 875;
	if (token == "semi-expanded") return 1125;
	if (token == "expanded") return 1250;
	if (token == "extra-expanded") return 1500;
	if (token == "ultra-expanded") return 2000;
	char *end = nullptr;
	const double number = std::strtod(token.c_str(), &end);
	if (!std::isfinite(number) || number <= 0 || !end || std::strcmp(end, "%") != 0) return -1;
	return static_cast<int>(std::clamp(std::round(number * 10.0), 1.0, 32767.0));
}

int fontWeightValue(const std::string &rawValue)
{
	const std::string value = toLowerAscii(trimCssValue(rawValue));
	if (value.empty() || value == "normal") return 400;
	if (value == "bold" || value == "bolder") return 700;
	if (value == "lighter") return 300;
	char *end = nullptr;
	const double number = std::strtod(value.c_str(), &end);
	if (!end || end == value.c_str()) return 400;
	while (*end == ' ') ++end;
	if (*end != '\0') return 400;
	return std::clamp(roundToInt(number), 1, 1000);
}

int clampColorChannel(int value)
{
	if (value < 0) return 0;
	if (value > 255) return 255;
	return value;
}

double parseAngleDegrees(const std::string &value);
int numericRotateTenths(double degrees);

int clampAlphaChannel(double value)
{
	if (value <= 1.0) value *= 255.0;
	if (value < 0.0) return 0;
	if (value > 255.0) return 255;
	return static_cast<int>(value + 0.5);
}

struct ParsedCssColor {
	int r = 255;
	int g = 255;
	int b = 255;
	int a = 255;
	bool valid = false;
};

int hexDigitValue(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

bool parseHexPair(const std::string &value, std::size_t index, int &out)
{
	if (index + 1 >= value.size()) return false;
	const int hi = hexDigitValue(value[index]);
	const int lo = hexDigitValue(value[index + 1]);
	if (hi < 0 || lo < 0) return false;
	out = (hi << 4) | lo;
	return true;
}

bool parseHexCssColor(const std::string &value, ParsedCssColor &out)
{
	if (value.empty() || value[0] != '#') return false;
	if (value.size() == 4 || value.size() == 5) {
		const int r = hexDigitValue(value[1]);
		const int g = hexDigitValue(value[2]);
		const int b = hexDigitValue(value[3]);
		const int a = value.size() == 5 ? hexDigitValue(value[4]) : 15;
		if (r < 0 || g < 0 || b < 0 || a < 0) return false;
		out.r = (r << 4) | r;
		out.g = (g << 4) | g;
		out.b = (b << 4) | b;
		out.a = (a << 4) | a;
		out.valid = true;
		return true;
	}
	if (value.size() == 7 || value.size() == 9) {
		if (!parseHexPair(value, 1, out.r) ||
		    !parseHexPair(value, 3, out.g) ||
		    !parseHexPair(value, 5, out.b))
			return false;
		if (value.size() == 9 && !parseHexPair(value, 7, out.a)) return false;
		if (value.size() == 7) out.a = 255;
		out.valid = true;
		return true;
	}
	return false;
}

bool parseRgbFunction(const std::string &value, ParsedCssColor &out)
{
	const std::size_t open = value.find('(');
	const std::size_t close = value.find(')', open == std::string::npos ? 0 : open);
	if (open == std::string::npos || close == std::string::npos) return false;
	const std::string name = toLowerAscii(trimCssValue(value.substr(0, open)));
	if (name != "rgb" && name != "rgba") return false;
	const auto parts = splitTopLevel(value.substr(open + 1, close - open - 1), ',');
	if (parts.size() < 3) return false;
	out.r = clampColorChannel(static_cast<int>(std::strtod(parts[0].c_str(), nullptr)));
	out.g = clampColorChannel(static_cast<int>(std::strtod(parts[1].c_str(), nullptr)));
	out.b = clampColorChannel(static_cast<int>(std::strtod(parts[2].c_str(), nullptr)));
	out.a = parts.size() >= 4 ? clampAlphaChannel(std::strtod(parts[3].c_str(), nullptr)) : 255;
	out.valid = true;
	return true;
}

std::string firstColorToken(const std::string &value)
{
	std::size_t rgb = value.find("rgb(");
	std::size_t rgba = value.find("rgba(");
	if (rgba != std::string::npos && (rgb == std::string::npos || rgba < rgb)) rgb = rgba;
	std::size_t hex = value.find('#');
	if (rgb != std::string::npos && (hex == std::string::npos || rgb < hex)) {
		int depth = 0;
		for (std::size_t i = rgb; i < value.size(); ++i) {
			if (value[i] == '(') depth++;
			else if (value[i] == ')' && --depth == 0) return value.substr(rgb, i - rgb + 1);
		}
		return value.substr(rgb);
	}
	if (hex != std::string::npos) {
		std::size_t end = hex + 1;
		while (end < value.size() && std::isxdigit(static_cast<unsigned char>(value[end]))) ++end;
		return value.substr(hex, end - hex);
	}
	return trimCssValue(value);
}

// Parse to a RAW (pre-panel-swap) native style-value int. Callers route through
// setStyleValue/pixelFromStyleValue (border fallback, keyframe colours), which
// applies the panel byte-swap on 16-bit boards; identity on full-colour boards.
ParsedCssColor parseCssColor(const std::string &value);

int parseColorStyleValue(const std::string &value)
{
#if GEA_RECPROF
	g_profColorCalls++;
	const int64_t _ct = recNow();
	struct ColorTimer { int64_t s; ~ColorTimer() { g_profColorUs += recNow() - s; } } _colorTimer{_ct};
#endif
	const std::string colorValue = firstColorToken(value);
	const ParsedCssColor parsed = parseCssColor(colorValue);
	if (parsed.valid) return static_cast<int>(gea::framework::graphics::pixel::nativeStyleValue(parsed.r, parsed.g, parsed.b));
	return static_cast<int>(gea::framework::graphics::pixel::nativeStyleValue(255, 255, 255));
}

ParsedCssColor parseCssColor(const std::string &value)
{
	const std::string colorValue = trimCssValue(value);
	if (toLowerAscii(colorValue) == "transparent") {
		ParsedCssColor parsed;
		parsed.r = 0;
		parsed.g = 0;
		parsed.b = 0;
		parsed.a = 0;
		parsed.valid = true;
		return parsed;
	}
	ParsedCssColor parsed;
	if (parseRgbFunction(colorValue, parsed)) return parsed;
	if (parseHexCssColor(colorValue, parsed)) return parsed;
	// CSS Color 4 named colors: https://www.w3.org/TR/css-color-4/#named-colors
	static constexpr struct { const char *name; std::uint32_t rgb; } namedColors[] = {
		{"aliceblue", 0xf0f8ff},
		{"antiquewhite", 0xfaebd7},
		{"aqua", 0x00ffff},
		{"aquamarine", 0x7fffd4},
		{"azure", 0xf0ffff},
		{"beige", 0xf5f5dc},
		{"bisque", 0xffe4c4},
		{"black", 0x000000},
		{"blanchedalmond", 0xffebcd},
		{"blue", 0x0000ff},
		{"blueviolet", 0x8a2be2},
		{"brown", 0xa52a2a},
		{"burlywood", 0xdeb887},
		{"cadetblue", 0x5f9ea0},
		{"chartreuse", 0x7fff00},
		{"chocolate", 0xd2691e},
		{"coral", 0xff7f50},
		{"cornflowerblue", 0x6495ed},
		{"cornsilk", 0xfff8dc},
		{"crimson", 0xdc143c},
		{"cyan", 0x00ffff},
		{"darkblue", 0x00008b},
		{"darkcyan", 0x008b8b},
		{"darkgoldenrod", 0xb8860b},
		{"darkgray", 0xa9a9a9},
		{"darkgreen", 0x006400},
		{"darkgrey", 0xa9a9a9},
		{"darkkhaki", 0xbdb76b},
		{"darkmagenta", 0x8b008b},
		{"darkolivegreen", 0x556b2f},
		{"darkorange", 0xff8c00},
		{"darkorchid", 0x9932cc},
		{"darkred", 0x8b0000},
		{"darksalmon", 0xe9967a},
		{"darkseagreen", 0x8fbc8f},
		{"darkslateblue", 0x483d8b},
		{"darkslategray", 0x2f4f4f},
		{"darkslategrey", 0x2f4f4f},
		{"darkturquoise", 0x00ced1},
		{"darkviolet", 0x9400d3},
		{"deeppink", 0xff1493},
		{"deepskyblue", 0x00bfff},
		{"dimgray", 0x696969},
		{"dimgrey", 0x696969},
		{"dodgerblue", 0x1e90ff},
		{"firebrick", 0xb22222},
		{"floralwhite", 0xfffaf0},
		{"forestgreen", 0x228b22},
		{"fuchsia", 0xff00ff},
		{"gainsboro", 0xdcdcdc},
		{"ghostwhite", 0xf8f8ff},
		{"gold", 0xffd700},
		{"goldenrod", 0xdaa520},
		{"gray", 0x808080},
		{"green", 0x008000},
		{"greenyellow", 0xadff2f},
		{"grey", 0x808080},
		{"honeydew", 0xf0fff0},
		{"hotpink", 0xff69b4},
		{"indianred", 0xcd5c5c},
		{"indigo", 0x4b0082},
		{"ivory", 0xfffff0},
		{"khaki", 0xf0e68c},
		{"lavender", 0xe6e6fa},
		{"lavenderblush", 0xfff0f5},
		{"lawngreen", 0x7cfc00},
		{"lemonchiffon", 0xfffacd},
		{"lightblue", 0xadd8e6},
		{"lightcoral", 0xf08080},
		{"lightcyan", 0xe0ffff},
		{"lightgoldenrodyellow", 0xfafad2},
		{"lightgray", 0xd3d3d3},
		{"lightgreen", 0x90ee90},
		{"lightgrey", 0xd3d3d3},
		{"lightpink", 0xffb6c1},
		{"lightsalmon", 0xffa07a},
		{"lightseagreen", 0x20b2aa},
		{"lightskyblue", 0x87cefa},
		{"lightslategray", 0x778899},
		{"lightslategrey", 0x778899},
		{"lightsteelblue", 0xb0c4de},
		{"lightyellow", 0xffffe0},
		{"lime", 0x00ff00},
		{"limegreen", 0x32cd32},
		{"linen", 0xfaf0e6},
		{"magenta", 0xff00ff},
		{"maroon", 0x800000},
		{"mediumaquamarine", 0x66cdaa},
		{"mediumblue", 0x0000cd},
		{"mediumorchid", 0xba55d3},
		{"mediumpurple", 0x9370db},
		{"mediumseagreen", 0x3cb371},
		{"mediumslateblue", 0x7b68ee},
		{"mediumspringgreen", 0x00fa9a},
		{"mediumturquoise", 0x48d1cc},
		{"mediumvioletred", 0xc71585},
		{"midnightblue", 0x191970},
		{"mintcream", 0xf5fffa},
		{"mistyrose", 0xffe4e1},
		{"moccasin", 0xffe4b5},
		{"navajowhite", 0xffdead},
		{"navy", 0x000080},
		{"oldlace", 0xfdf5e6},
		{"olive", 0x808000},
		{"olivedrab", 0x6b8e23},
		{"orange", 0xffa500},
		{"orangered", 0xff4500},
		{"orchid", 0xda70d6},
		{"palegoldenrod", 0xeee8aa},
		{"palegreen", 0x98fb98},
		{"paleturquoise", 0xafeeee},
		{"palevioletred", 0xdb7093},
		{"papayawhip", 0xffefd5},
		{"peachpuff", 0xffdab9},
		{"peru", 0xcd853f},
		{"pink", 0xffc0cb},
		{"plum", 0xdda0dd},
		{"powderblue", 0xb0e0e6},
		{"purple", 0x800080},
		{"rebeccapurple", 0x663399},
		{"red", 0xff0000},
		{"rosybrown", 0xbc8f8f},
		{"royalblue", 0x4169e1},
		{"saddlebrown", 0x8b4513},
		{"salmon", 0xfa8072},
		{"sandybrown", 0xf4a460},
		{"seagreen", 0x2e8b57},
		{"seashell", 0xfff5ee},
		{"sienna", 0xa0522d},
		{"silver", 0xc0c0c0},
		{"skyblue", 0x87ceeb},
		{"slateblue", 0x6a5acd},
		{"slategray", 0x708090},
		{"slategrey", 0x708090},
		{"snow", 0xfffafa},
		{"springgreen", 0x00ff7f},
		{"steelblue", 0x4682b4},
		{"tan", 0xd2b48c},
		{"teal", 0x008080},
		{"thistle", 0xd8bfd8},
		{"tomato", 0xff6347},
		{"turquoise", 0x40e0d0},
		{"violet", 0xee82ee},
		{"wheat", 0xf5deb3},
		{"white", 0xffffff},
		{"whitesmoke", 0xf5f5f5},
		{"yellow", 0xffff00},
		{"yellowgreen", 0x9acd32},
	};
	const std::string lower = toLowerAscii(colorValue);
	for (const auto &color : namedColors) {
		if (lower != color.name) continue;
		parsed.r = (color.rgb >> 16) & 255;
		parsed.g = (color.rgb >> 8) & 255;
		parsed.b = color.rgb & 255;
		parsed.a = 255;
		parsed.valid = true;
		break;
	}
	return parsed;
}

// RAW (pre-panel-swap) native style-value for colours applied via setStyleValue()
// -> Tree::setStyle() -> StyleValues::pixelFromStyleValue(), which applies the
// panel byte-swap once on 16-bit boards (must be raw here or colours double-swap,
// e.g. cream text rendered periwinkle). Colours written straight into node.computedStyle()
// (gradient stops, grid lines) bypass that swap and use cssColorNative() instead.
// On full-colour boards there is no panel concept, so both are identical RGBA8888.
gea::framework::graphics::pixel::native_t cssColorStyleValue(const ParsedCssColor &color)
{
	return gea::framework::graphics::pixel::nativeStyleValue(color.r, color.g, color.b);
}

// Final native pixel for colours written DIRECTLY into node.style (gradient stops,
// grid colours) which skip setStyleValue/pixelFromStyleValue and so must already be
// in the board's framebuffer form (panel-order RGB565 / RGBA8888).
gea::framework::graphics::pixel::native_t cssColorNative(const ParsedCssColor &color)
{
	return gea::framework::graphics::pixel::nativeColor(color.r, color.g, color.b);
}

CachedCssColor cachedCssColorForValue(const std::string &raw)
{
	const std::string key = trimCssValue(raw);
	if (key.empty()) return {};
	auto &cache = compiledCssColorCache();
	const auto it = cache.find(key);
	if (it != cache.end()) return it->second;
	CachedCssColor out;
	const ParsedCssColor color = parseCssColor(firstColorToken(key));
	if (color.valid) {
		out.styleColor = static_cast<std::int32_t>(cssColorStyleValue(color));
		out.nativeColor = static_cast<std::int32_t>(cssColorNative(color));
		out.alpha = static_cast<std::uint8_t>(color.a);
		out.valid = true;
	}
	cache.emplace(key, out);
	return out;
}

const CssLengthSpec *cachedCompiledCssLengthSpec(const std::string &raw);

bool tryPreResolveStaticCustomLengthSpec(const CssLengthSpec &length, int nodeId, CssLengthSpec &out);

void setCustomPropertyValue(NodeCustomPropertyStore &store, CssAtomId name, const std::string &value)
{
	clearCustomPropertyLookupCache();
	const CachedCssColor color = cachedCssColorForValue(value);
	if (color.valid) {
		store.setColor(name,
		               value,
		               color.styleColor,
		               color.nativeColor,
		               color.alpha);
		return;
	}
#if GEA_CSS_CUSTOM_PROPERTY_LENGTHS
	if (const CssLengthSpec *length = cachedCompiledCssLengthSpec(value)) {
		store.setLength(name, value, length->value, static_cast<std::uint8_t>(length->unit));
		return;
	}
#endif
	store.set(name, value);
}

void setCustomPropertyRuleValue(NodeCustomPropertyStore &store,
                                CssAtomId name,
                                const CssText &text,
                                int nodeId,
                                std::uint16_t compiledHandle)
{
	clearCustomPropertyLookupCache();
	const std::string value = text.str();
	const auto &compiledValues = compiledCssValues();
	if (compiledHandle < compiledValues.size()) {
		const CssCompiledValue &compiled = compiledValues[compiledHandle];
		if (compiled.declaration == CssDeclarationId::Custom) {
			if (compiled.kind == CssCompiledKind::Color) {
				store.setColor(name,
				               value,
				               compiled.values[0],
				               compiled.values[1],
				               static_cast<std::uint8_t>(compiled.values[2]));
				return;
			}
#if GEA_CSS_CUSTOM_PROPERTY_LENGTHS
			if (compiled.kind == CssCompiledKind::Length) {
				CssLengthSpec storedLength;
				if (tryPreResolveStaticCustomLengthSpec(compiled.lengths[0], nodeId, storedLength)) {
					store.setLength(name,
					                value,
					                storedLength.value,
					                static_cast<std::uint8_t>(storedLength.unit));
					return;
				}
				store.setLength(name,
				                value,
				                compiled.lengths[0].value,
				                static_cast<std::uint8_t>(compiled.lengths[0].unit));
				return;
			}
#endif
		}
	}
	setCustomPropertyValue(store, name, value);
}

ParsedCssColor parseGradientColorStop(const std::string &value)
{
	const std::string token = trimCssValue(value);
	if (token.rfind("rgb", 0) == 0 || token.rfind("rgba", 0) == 0 || token.find('#') != std::string::npos)
		return parseCssColor(firstColorToken(token));
	const std::size_t end = token.find_first_of(" \t\r\n");
	return parseCssColor(end == std::string::npos ? token : token.substr(0, end));
}

std::string gradientColorTokenForStop(const std::string &stop)
{
	const auto words = splitFunctionAwareWords(stop);
	if (!words.empty()) return words[0];
	const std::string token = firstColorToken(stop);
	const std::string trimmed = trimCssValue(stop);
	if (token == trimmed) {
		const std::size_t end = token.find_first_of(" \t\r\n");
		if (end != std::string::npos) return token.substr(0, end);
	}
	return token;
}

struct ParsedLinearGradient {
	bool valid = false;
	int angleTenths = 1800;
	ParsedCssColor from;
	ParsedCssColor mid;
	ParsedCssColor to;
	int midStopPermille = 500;
	int toStopPermille = 1000;
	bool hasMid = false;
	std::uint8_t space = 0;
};

struct ParsedRadialGradient {
	bool valid = false;
	ParsedCssColor from;
	ParsedCssColor to;
	int stopPermille = 1000;
	int fromStop = 0; // permille, or centi-px with kRadialGradientPxStops
	int units = 0;    // kRadialGradientPxStops | kRadialGradientCircle
	int cxPermille = 500;
	int cyPermille = 500;
	int rxPermille = 1000;
	int ryPermille = 1000;
};

struct ParsedGradientLineLayer {
	bool valid = false;
	bool vertical = false;
	ParsedCssColor color;
	int lineWidth = 1;
};

std::string lastFunctionCall(const std::string &value, const std::string &name)
{
	const std::string needle = name + "(";
	std::string found;
	std::size_t search = 0;
	while (true) {
		const std::size_t start = value.find(needle, search);
		if (start == std::string::npos) break;
		std::size_t i = start + needle.size();
		int depth = 1;
		while (i < value.size() && depth > 0) {
			if (value[i] == '(') depth++;
			else if (value[i] == ')') depth--;
			++i;
		}
		if (depth == 0) found = value.substr(start, i - start);
		search = start + needle.size();
	}
	return found;
}

int colorStopLength(const std::string &stop, int nodeId)
{
	const std::string token = gradientColorTokenForStop(stop);
	const std::size_t tokenStart = stop.find(token);
	const std::string rest = tokenStart == std::string::npos
	    ? std::string()
	    : trimCssValue(stop.substr(tokenStart + token.size()));
	if (rest.empty()) return 0;
	const auto parts = splitWords(rest);
	if (parts.empty()) return 0;
	return parseLengthForNode(parts[0], nodeId, LengthAxis::None);
}

int colorStopPermilleWithLimit(const std::string &stop, int fallback, bool clampToGradientBox)
{
	const std::string token = gradientColorTokenForStop(stop);
	const std::size_t tokenStart = stop.find(token);
	const std::string rest = tokenStart == std::string::npos
	    ? std::string()
	    : trimCssValue(stop.substr(tokenStart + token.size()));
	if (rest.empty()) return fallback;
	const auto parts = splitWords(rest);
	if (parts.empty()) return fallback;
	const std::string first = trimCssValue(parts[0]);
	if (first.find('%') == std::string::npos) return fallback;
	const double percent = std::strtod(first.c_str(), nullptr);
	if (!std::isfinite(percent)) return fallback;
	int permille = static_cast<int>(percent * 10.0 + (percent >= 0.0 ? 0.5 : -0.5));
	if (permille < 0) permille = 0;
	if (clampToGradientBox && permille > 1000) permille = 1000;
	else if (!clampToGradientBox && permille > 60000) permille = 60000;
	return permille;
}

int colorStopPermille(const std::string &stop, int fallback)
{
	return colorStopPermilleWithLimit(stop, fallback, true);
}

int colorStopPermilleUnclamped(const std::string &stop, int fallback)
{
	return colorStopPermilleWithLimit(stop, fallback, false);
}

// A colour stop's position as an absolute length in 1/100 px. Returns false
// when the stop is positioned in another unit (percent, em, ...); `positioned`
// says whether the stop carries a position at all (an unpositioned stop is
// compatible with either unit system).
bool colorStopCentiPx(const std::string &stop, int &centiPx, bool &positioned)
{
	centiPx = 0;
	positioned = false;
	const std::string token = gradientColorTokenForStop(stop);
	const std::size_t tokenStart = stop.find(token);
	const std::string rest = tokenStart == std::string::npos
	    ? std::string()
	    : trimCssValue(stop.substr(tokenStart + token.size()));
	if (rest.empty()) return true;
	const auto parts = splitWords(rest);
	if (parts.empty()) return true;
	positioned = true;
	const std::string first = toLowerAscii(trimCssValue(parts[0]));
	char *end = nullptr;
	const double number = std::strtod(first.c_str(), &end);
	if (!end || end == first.c_str() || !std::isfinite(number) || number < 0.0) return false;
	const std::string unit(end);
	if (unit != "px" && !(unit.empty() && number == 0.0)) return false;
	centiPx = static_cast<int>(std::min(65535.0, number * 100.0 + 0.5));
	return true;
}

int parsePercentPermille(const std::string &part, int fallback)
{
	const std::string value = trimCssValue(part);
	if (value.find('%') == std::string::npos) return fallback;
	const double percent = std::strtod(value.c_str(), nullptr);
	if (!std::isfinite(percent)) return fallback;
	return static_cast<int>(percent * 10.0 + (percent >= 0.0 ? 0.5 : -0.5));
}

bool gradientLineIsVertical(int angleTenths)
{
	const double angleRadians = (static_cast<double>(angleTenths) * 3.14159265358979323846) / 1800.0;
	const double dx = std::sin(angleRadians);
	const double dy = -std::cos(angleRadians);
	return std::fabs(dx) >= std::fabs(dy);
}

ParsedGradientLineLayer parseGradientLineLayer(const std::string &value, int nodeId)
{
	ParsedGradientLineLayer layer;
	const std::string call = lastFunctionCall(value, "linear-gradient");
	if (call.empty()) return layer;
	const std::string inner = functionInner(call, "linear-gradient");
	const auto parts = splitTopLevel(inner, ',');
	if (parts.size() < 2) return layer;

	std::size_t colorStart = 0;
	int angleTenths = 1800;
	const std::string first = trimCssValue(parts[0]);
	if (first.find("deg") != std::string::npos || first.find("turn") != std::string::npos || first.find("rad") != std::string::npos) {
		angleTenths = numericRotateTenths(parseAngleDegrees(first));
		colorStart = 1;
	} else if (first.rfind("to ", 0) == 0) {
		const std::string direction = toLowerAscii(first);
		if (direction.find("right") != std::string::npos) angleTenths = 900;
		else if (direction.find("left") != std::string::npos) angleTenths = 2700;
		else if (direction.find("top") != std::string::npos) angleTenths = 0;
		else angleTenths = 1800;
		colorStart = 1;
	}
	if (colorStart + 1 >= parts.size()) return layer;

	const ParsedCssColor firstColor = parseGradientColorStop(parts[colorStart]);
	const ParsedCssColor secondColor = parseGradientColorStop(parts[colorStart + 1]);
	const int firstLength = colorStopLength(parts[colorStart], nodeId);
	const int secondLength = colorStopLength(parts[colorStart + 1], nodeId);
	if (!firstColor.valid || !secondColor.valid || firstColor.a == 0 || secondColor.a != 0 || firstLength <= 0) return layer;
	if (secondLength > 0 && secondLength != firstLength) return layer;

	layer.valid = true;
	layer.vertical = gradientLineIsVertical(angleTenths);
	layer.color = firstColor;
	layer.lineWidth = firstLength;
	return layer;
}

// A linear-gradient()'s first argument: an angle or `to` direction and an
// interpolation space, `in <colorspace> [<hue-interpolation-method> hue]`, in
// either order (CSS Images 4). 1 when it is that prelude, 0 when it is a color
// stop instead, -1 when it is an invalid prelude.
int linearGradientPrelude(const std::string &argument, int &angleTenths, int &space)
{
	const auto words = splitWords(toLowerAscii(trimCssValue(argument)));
	std::string direction;
	bool interpolation = false;
	for (std::size_t i = 0; i < words.size(); ++i) {
		if (words[i] != "in") {
			direction += (direction.empty() ? "" : " ") + words[i];
			continue;
		}
		if (interpolation || i + 1 >= words.size()) return -1;
		const int named = gradient_space::spaceFromKeyword(words[++i]);
		if (named < 0) return -1;
		int hue = gradient_space::kShorter;
		if (i + 2 < words.size() && words[i + 2] == "hue") {
			hue = gradient_space::hueFromKeyword(words[i + 1]);
			if (hue < 0 || !gradient_space::polar(named)) return -1;
			i += 2;
		}
		space = gradient_space::pack(named, hue);
		interpolation = true;
	}
	if (direction.find("deg") != std::string::npos || direction.find("turn") != std::string::npos ||
	    direction.find("rad") != std::string::npos) {
		angleTenths = numericRotateTenths(parseAngleDegrees(direction));
		return 1;
	}
	if (direction.rfind("to ", 0) == 0) {
		if (direction.find("right") != std::string::npos) angleTenths = 900;
		else if (direction.find("left") != std::string::npos) angleTenths = 2700;
		else if (direction.find("top") != std::string::npos) angleTenths = 0;
		else angleTenths = 1800;
		return 1;
	}
	if (!interpolation) return 0;
	return direction.empty() ? 1 : -1;
}

ParsedLinearGradient parseLinearGradient(const std::string &value)
{
	ParsedLinearGradient gradient;
	const std::string call = lastFunctionCall(value, "linear-gradient");
	if (call.empty()) return gradient;
	const std::string inner = functionInner(call, "linear-gradient");
	const auto parts = splitTopLevel(inner, ',');
	if (parts.size() < 2) return gradient;

	std::size_t colorStart = 0;
	int space = 0;
	switch (linearGradientPrelude(parts[0], gradient.angleTenths, space)) {
	case -1: return gradient;
	case 1: colorStart = 1; break;
	default: break;
	}
	gradient.space = static_cast<std::uint8_t>(space);
	if (colorStart >= parts.size()) return gradient;

	gradient.from = parseGradientColorStop(parts[colorStart]);
	if (parts.size() == colorStart + 2) {
		const int fromStop = colorStopPermille(parts[colorStart], -1);
		if (fromStop > 0 && fromStop < 1000) {
			gradient.mid = gradient.from;
			gradient.midStopPermille = fromStop;
			gradient.hasMid = gradient.mid.valid;
		}
	} else if (parts.size() > colorStart + 2) {
		gradient.mid = parseGradientColorStop(parts[colorStart + 1]);
		gradient.midStopPermille = colorStopPermille(parts[colorStart + 1], 500);
		gradient.hasMid = gradient.mid.valid;
	}
	gradient.to = parseGradientColorStop(parts.back());
	gradient.toStopPermille = colorStopPermilleUnclamped(parts.back(), 1000);
	if (gradient.toStopPermille <= 0) gradient.toStopPermille = 1;
	if (gradient.hasMid && gradient.toStopPermille <= gradient.midStopPermille)
		gradient.toStopPermille = gradient.midStopPermille + 1;
	gradient.valid = gradient.from.valid && gradient.to.valid;
	return gradient;
}

ParsedRadialGradient parseRadialGradient(const std::string &value)
{
	ParsedRadialGradient gradient;
	const std::string call = lastFunctionCall(value, "radial-gradient");
	if (call.empty()) return gradient;
	const std::string inner = functionInner(call, "radial-gradient");
	const auto parts = splitTopLevel(inner, ',');
	if (parts.size() < 2) return gradient;

	std::size_t colorStart = 0;
	const ParsedCssColor firstMaybeColor = parseGradientColorStop(parts[0]);
	if (!firstMaybeColor.valid) {
		colorStart = 1;
		const auto words = splitWords(parts[0]);
		std::size_t atIndex = words.size();
		for (std::size_t i = 0; i < words.size(); ++i) {
			if (toLowerAscii(words[i]) == "at") {
				atIndex = i;
				break;
			}
		}

		std::vector<std::string> sizeWords;
		for (std::size_t i = 0; i < atIndex; ++i) {
			const std::string lower = toLowerAscii(words[i]);
			if (lower == "circle") gradient.units |= kRadialGradientCircle;
			if (lower == "circle" || lower == "ellipse" || lower == "closest-side" ||
			    lower == "closest-corner" || lower == "farthest-side" || lower == "farthest-corner")
				continue;
			sizeWords.push_back(words[i]);
		}
		if (!sizeWords.empty()) gradient.rxPermille = parsePercentPermille(sizeWords[0], gradient.rxPermille);
		if (sizeWords.size() > 1) gradient.ryPermille = parsePercentPermille(sizeWords[1], gradient.ryPermille);
		else if (!sizeWords.empty()) gradient.ryPermille = gradient.rxPermille;

		if (atIndex < words.size()) {
			std::vector<std::string> centerWords;
			for (std::size_t i = atIndex + 1; i < words.size(); ++i) centerWords.push_back(words[i]);
			if (!centerWords.empty()) gradient.cxPermille = parseOriginPart(centerWords[0], gradient.cxPermille);
			if (centerWords.size() > 1) gradient.cyPermille = parseOriginPart(centerWords[1], gradient.cyPermille);
		}
	}
	if (colorStart + 1 >= parts.size()) return gradient;

	gradient.from = parseGradientColorStop(parts[colorStart]);
	gradient.to = parseGradientColorStop(parts.back());
	int fromCentiPx = 0, toCentiPx = 0;
	bool fromPositioned = false, toPositioned = false;
	const bool fromPx = colorStopCentiPx(parts[colorStart], fromCentiPx, fromPositioned);
	const bool toPx = colorStopCentiPx(parts.back(), toCentiPx, toPositioned);
	if (fromPx && toPx && toPositioned) {
		// Absolute stops: `red 1px, transparent 1.4px` is a 1px solid disc
		// fading out by 1.4px, whatever size the gradient box is.
		gradient.units |= kRadialGradientPxStops;
		gradient.fromStop = std::min(fromCentiPx, 65534);
		gradient.stopPermille = std::max(gradient.fromStop + 1, std::min(toCentiPx, 65535));
	} else {
		gradient.stopPermille = colorStopPermille(parts.back(), 1000);
		if (gradient.stopPermille <= 0) gradient.stopPermille = 1;
		gradient.fromStop = std::max(0, std::min(colorStopPermille(parts[colorStart], 0), gradient.stopPermille - 1));
	}
	gradient.valid = gradient.from.valid && gradient.to.valid;
	return gradient;
}

// CSS <integer>, with saturation at the engine's signed 32-bit range.
// Reject units, fractions and trailing garbage instead of accepting a prefix.
bool parseOrder(const std::string &raw, int &result)
{
	const std::string value = trimCssValue(raw);
	std::size_t i = 0;
	bool negative = false;
	if (!value.empty() && (value[0] == '+' || value[0] == '-')) {
		negative = value[0] == '-';
		++i;
	}
	if (i == value.size()) return false;
	const std::uint64_t limit = negative ? 2147483648ull : 2147483647ull;
	std::uint64_t number = 0;
	for (; i < value.size(); ++i) {
		if (value[i] < '0' || value[i] > '9') return false;
		number = std::min(limit, number * 10 + static_cast<unsigned>(value[i] - '0'));
	}
	result = static_cast<int>(negative ? -static_cast<std::int64_t>(number) : static_cast<std::int64_t>(number));
	return true;
}

bool parseGridLine(const std::string &raw, int &out)
{
	const auto words = splitFunctionAwareWords(toLowerAscii(trimCssValue(raw)));
	if (words.size() == 1 && words[0] == "auto") { out = 0; return true; }
	bool span = words.size() == 2 && (words[0] == "span" || words[1] == "span");
	if (words.size() != 1 && !span) return false;
	const auto &number = span && words[0] == "span" ? words[1] : words[0];
	int value;
	if (!parseOrder(number, value) || value == 0 || (span && value < 0)) return false;
	value = std::max(-32767, std::min(32767, value));
	out = span ? kGridLineSpan + value : value;
	return true;
}

int flexAlignValue(const std::string &raw)
{
	const std::string value = toLowerAscii(trimCssValue(raw));
	const auto words = splitFunctionAwareWords(value);
	if (words.size() == 2 && ((words[0] == "first" && words[1] == "baseline") ||
	    (words[0] == "baseline" && words[1] == "first"))) return 5;
	if (words.size() == 2 && ((words[0] == "last" && words[1] == "baseline") ||
	    (words[0] == "baseline" && words[1] == "last"))) return kAlignLastBaseline;
	if (words.size() == 2 && (words[0] == "safe" || words[0] == "unsafe")) {
		const auto &position = words[1];
		int align = position == "center" ? 1 : position == "end" ? kAlignEnd : position == "flex-end" ? 2 :
		            position == "start" ? kAlignStart : position == "flex-start" ? 6 : -1;
		if (align >= 0) return align | (words[0] == "safe" ? kAlignSafe : kAlignUnsafe);
		return -2;
	}
	if (!words.empty() && (words[0] == "safe" || words[0] == "unsafe")) return -2;
	if (value == "center") return 1;
	if (value == "flex-end") return 2;
	if (value == "end") return kAlignEnd;
	if (value == "space-between") return 3;
	if (value == "space-around") return 4;
	if (value == "space-evenly") return kAlignSpaceEvenly;
	if (value == "baseline") return 5;
	if (value == "flex-start") return 6;
	if (value == "start") return kAlignStart;
	if (value == "normal" || value == "stretch" || value == "initial" || value == "unset") return 0;
	return -2;
}

int displayValue(const std::string &value)
{
	if (value == "none") return kDisplayNone;
	if (value == "grid") return kDisplayGrid;
	if (value == "inline-grid") return kDisplayGrid | (kDisplayInline << kDisplayFlagShift);
	if (value == "flex") return kDisplayFlex;
	if (value == "inline-flex") return kDisplayFlex | (kDisplayInline << kDisplayFlagShift);
	if (value == "flow-root") return kDisplayBlock | (kDisplayFlowRoot << kDisplayFlagShift);
	if (value == "inline") return kDisplayBlock | (kDisplayInline << kDisplayFlagShift);
	if (value == "inline-block") return kDisplayBlock | ((kDisplayInline | kDisplayFlowRoot) << kDisplayFlagShift);
#if GEA_CSS_TABLES
	if (value.compare(0, 5, "table") == 0) {
		static const char *const parts[] = {"table", "table-row-group", "table-header-group", "table-footer-group",
		                                    "table-row", "table-cell", "table-caption", "table-column", "table-column-group"};
		for (int role = kTableRoleTable; role <= kTableRoleColumnGroup; ++role)
			if (value == parts[role - 1])
				return (role >= kTableRoleColumn ? kDisplayNone : kDisplayBlock) | (role << kTableRoleShift);
	}
#endif
	return kDisplayBlock;
}

int imageFitValue(const std::string &value)
{
	const std::string lower = toLowerAscii(trimCssValue(value));
	if (lower == "contain") return 1;
	if (lower == "cover") return 2;
	if (lower == "none") return 3;
	if (lower == "scale-down") return 4;
	return 0;
}

int flexDirectionValue(const std::string &value) { return value == "row" ? 1 : value == "row-reverse" ? 3 : value == "column-reverse" ? 2 : 0; }
int flexWrapValue(const std::string &value)
{
	const std::string lower = toLowerAscii(trimCssValue(value));
	if (lower == "nowrap" || lower == "initial" || lower == "unset") return 0;
	int wrap = 0, balance = 0;
	for (const auto &word : splitFunctionAwareWords(lower)) {
		if (word == "balance" && !balance) balance = 4;
		else if ((word == "wrap" || word == "wrap-reverse") && !wrap) wrap = word == "wrap" ? 1 : 2;
		else return -1;
	}
	return wrap || balance ? (wrap ? wrap : 1) | balance : -1;
}
int selfAlignValue(const std::string &raw, bool physical = false)
{
	const std::string value = toLowerAscii(trimCssValue(raw));
	const auto words = splitFunctionAwareWords(value);
	int overflow = 0;
	std::string position = value;
	if (words.size() == 2 && (words[0] == "safe" || words[0] == "unsafe")) {
		overflow = words[0] == "safe" ? kAlignSafe : kAlignUnsafe;
		position = words[1];
	}
	if (position == "self-start") return kAlignSelfStart | overflow;
	if (position == "self-end") return kAlignSelfEnd | overflow;
	// Without a default anchor box, anchor-center behaves as center (CSS Anchor
	// Positioning); Gea has no anchors.
	if (value == "anchor-center") return 1;
	if (physical && position == "left") return kAlignLeft | overflow;
	if (physical && position == "right") return kAlignRight | overflow;
	const int alignment = flexAlignValue(value);
	return isDistributedAlignment(alignment) ? -2 : alignment;
}

int alignSelfValue(const std::string &value) { return toLowerAscii(trimCssValue(value)) == "auto" ? -1 : selfAlignValue(value); }
// Only accept implemented self-alignment values. In particular, distribution
// keywords such as space-between must not reset an earlier valid declaration.
int justifySelfValue(const std::string &raw)
{
	const std::string value = toLowerAscii(trimCssValue(raw));
	if (value == "auto") return -1;
	if (value == "normal" || value == "stretch") return 0;
	if (value == "anchor-center") return 1;
	const int baseline = flexAlignValue(value);
	if (baseline == 5 || baseline == kAlignLastBaseline) return baseline;
	const auto words = splitFunctionAwareWords(value);
	std::string position = value;
	if (words.size() == 2 && (words[0] == "safe" || words[0] == "unsafe")) position = words[1];
	if (position != "center" && position != "start" && position != "end" &&
	    position != "flex-start" && position != "flex-end" && position != "self-start" && position != "self-end" &&
	    position != "left" && position != "right") return -2;
	return selfAlignValue(value, true);
}

bool alignmentShorthandProperties(CssDeclarationId declaration, Property &align, Property &justify)
{
	switch (declaration) {
	case CssDeclarationId::PlaceItems: align = Property::AlignItems; justify = Property::JustifyItems; return true;
	case CssDeclarationId::PlaceContent: align = Property::AlignContent; justify = Property::JustifyContent; return true;
	case CssDeclarationId::PlaceSelf: align = Property::AlignSelf; justify = Property::JustifySelf; return true;
	default: return false;
	}
}

bool parseAlignmentShorthand(CssDeclarationId declaration, const std::string &raw, int &align, int &justify)
{
	const auto words = splitFunctionAwareWords(toLowerAscii(trimCssValue(raw)));
	if (words.empty() || words.size() > 4) return false;
	const bool content = declaration == CssDeclarationId::PlaceContent;
	const bool self = declaration == CssDeclarationId::PlaceSelf;
	if (words.size() == 1 && (words[0] == "initial" || words[0] == "unset")) {
		align = justify = self ? -1 : 0;
		return true;
	}
	for (const auto &word : words)
		if (word == "initial" || word == "unset" || word == "inherit" || word == "revert" || word == "revert-layer") return false;
	auto parse = [&](const std::string &value, bool second) {
		if (content) {
			const int v = flexAlignValue(value);
			return second && (v == 5 || v == kAlignLastBaseline) ? -2 : v;
		}
		if (second) {
			const int v = justifySelfValue(value);
			return !self && v == -1 ? -2 : v;
		}
		return self ? alignSelfValue(value) : selfAlignValue(value);
	};
	auto join = [&](std::size_t start, std::size_t end) {
		std::string value;
		for (auto i = start; i < end; ++i) { if (!value.empty()) value += ' '; value += words[i]; }
		return value;
	};
	for (std::size_t split = words.size(); split > 0; --split) {
		const auto first = join(0, split);
		const int a = parse(first, false);
		if (a < -1) continue;
		const auto second = split < words.size() ? join(split, words.size())
		    : content && (a == 5 || a == kAlignLastBaseline) ? "start" : first;
		const int b = parse(second, true);
		if (b < -1) continue;
		align = a; justify = b;
		return true;
	}
	return false;
}

int positionValue(const std::string &value)
{
	if (value == "absolute") return 1;
	if (value == "fixed") return kPositionFixed;
	if (value == "relative") return 2;
#if GEA_CSS_STICKY
	if (value == "sticky" || value == "-webkit-sticky") return kPositionSticky;
#endif
	return 0;
}

// 0 start, 1 center, 2 right, 3 left, 4 end; justify is unsupported and starts.
// LayoutEngine::physicalTextAlign resolves start and end by direction.
int textAlignValue(const std::string &value)
{
	if (value == "center") return 1;
	if (value == "right") return 2;
	if (value == "left") return 3;
	if (value == "end") return 4;
	return 0;
}

// Keywords only; a length or percentage shift keeps the previous value.
int verticalAlignValue(const std::string &value)
{
	static const char *const keywords[] = {"baseline", "top", "bottom", "middle", "text-top", "text-bottom", "sub", "super"};
	for (int i = 0; i < 8; ++i) if (value == keywords[i]) return i;
	return value == "initial" || value == "unset" ? 0 : -1;
}

// 0 = auto, else the physical alignment plus one: 1 left, 2 center, 3 right.
// start and end map as in ltr. Justification is unsupported and starts.
// CSS Text 4 `text-wrap-style` (1 = balance), or the style keyword of the
// `text-wrap` shorthand. pretty and stable lay out like auto here. -1 when the
// value is not one of them.
int textWrapStyleValue(const std::string &value, bool shorthand)
{
	int style = shorthand ? 0 : -1;
	for (const std::string &word : splitWords(toLowerAscii(trimCssValue(value)))) {
		if (word == "balance") style = 1;
		else if (word == "auto" || word == "pretty" || word == "stable") style = 0;
		else if (!shorthand || (word != "wrap" && word != "nowrap")) return -1;
	}
	return style;
}

int textAlignLastValue(const std::string &value)
{
	if (value == "left" || value == "start" || value == "justify") return 1;
	if (value == "center") return 2;
	if (value == "right" || value == "end") return 3;
	return 0;
}

// CSS `text-decoration` — only the values relevant to embedded UI are
// modeled: `none` (default), `underline`, and `line-through`. The
// renderer paints a 1-pixel horizontal line at a y-offset chosen per
// decoration kind; the value enum is what TextRenderer consults.
int textDecorationValue(const std::string &value)
{
	if (value == "line-through" || value == "strikethrough") return 2;
	if (value == "underline") return 1;
	return 0;
}

int textTransformValue(const std::string &value)
{
	const std::string lower = toLowerAscii(trimCssValue(value));
	if (lower == "uppercase") return 1;
	if (lower == "lowercase") return 2;
	if (lower == "capitalize") return 3;
	return 0;
}

int visibilityValue(const std::string &value)
{
	const auto lower = toLowerAscii(trimCssValue(value));
	if (lower == "visible") return 0;
	if (lower == "hidden") return 1;
	if (lower == "collapse") return 2;
	return -1;
}

// CSS `backface-visibility`: hidden => 1 (cull a face/text whose projected winding
// points away from the viewer), visible/default => 0.
int backfaceValue(const std::string &value)
{
	return toLowerAscii(trimCssValue(value)) == "hidden" ? 1 : 0;
}

int overflowValue(const std::string &value)
{
	const auto lower = toLowerAscii(trimCssValue(value));
	if (lower == "visible") return 0;
	if (lower == "hidden") return 1;
	if (lower == "scroll" || lower == "auto" || lower == "overlay") return 2;
	if (lower == "clip") return 3;
	return -1;
}

// Preserve the distinction between collapsing spaces, forced line breaks and
// soft wrapping. In particular, pre is not a single-line nowrap value.
int whiteSpaceValue(const std::string &value)
{
	const std::string lower = toLowerAscii(trimCssValue(value));
	if (lower == "nowrap") return 1;
	if (lower == "pre") return 2;
	if (lower == "pre-wrap") return 3;
	if (lower == "pre-line") return 4;
	if (lower == "break-spaces") return 5;
	return 0;
}

// CSS `text-overflow`: 1 (ellipsis) when an overflowing nowrap line should be
// truncated with a trailing "..."; 0 (clip — the default) otherwise.
int textOverflowValue(const std::string &value)
{
	return toLowerAscii(trimCssValue(value)) == "ellipsis" ? 1 : 0;
}

// CSS `pointer-events`: 1 (none — the node and its subtree are skipped during
// hit-testing so clicks fall through to whatever is behind) when "none";
// 0 (auto — the default) otherwise.
int pointerEventsValue(const std::string &value)
{
	return toLowerAscii(trimCssValue(value)) == "none" ? 1 : 0;
}

int parseOpacity(const std::string &value)
{
	double v = std::strtod(value.c_str(), nullptr);
	if (v <= 1.0) v *= 255.0;
	if (v < 0.0) v = 0.0;
	if (v > 255.0) v = 255.0;
	return static_cast<int>(v + 0.5);
}

int parseFilterBlurRadius(const std::string &value, int nodeId)
{
	const std::string text = trimCssValue(value);
	const std::string lower = toLowerAscii(text);
	if (lower.empty() || lower == "none") return 0;
	const std::size_t blur = lower.find("blur(");
	if (blur == std::string::npos) return 0;
	std::size_t i = blur + 5;
	int depth = 1;
	const std::size_t argStart = i;
	while (i < text.size() && depth > 0) {
		if (text[i] == '(') depth++;
		else if (text[i] == ')') depth--;
		++i;
	}
	if (depth != 0 || i <= argStart) return 0;
	int radius = parseLengthForNode(text.substr(argStart, i - argStart - 1), nodeId, LengthAxis::None);
	if (radius < 0) radius = 0;
	if (radius > 64) radius = 64;
	return radius;
}

std::vector<std::string> splitFunctionAwareWords(const std::string &value)
{
	std::vector<std::string> out;
	std::size_t i = 0;
	while (i < value.size()) {
		while (i < value.size() && static_cast<unsigned char>(value[i]) <= ' ') ++i;
		const std::size_t start = i;
		int depth = 0;
		while (i < value.size()) {
			const char c = value[i];
			if (c == '(') depth++;
			else if (c == ')' && depth > 0) depth--;
			else if (static_cast<unsigned char>(c) <= ' ' && depth == 0) break;
			++i;
		}
		if (i > start) out.push_back(value.substr(start, i - start));
	}
	return out;
}

bool isBoxShadowColorToken(const std::string &token)
{
	const std::string lower = toLowerAscii(trimCssValue(token));
	return parseCssColor(lower).valid;
}

struct ParsedBoxShadow {
	bool valid = false;
	bool inset = false;
	int offsetX = 0;
	int offsetY = 0;
	int blur = 0;
	int spread = 0;
	ParsedCssColor color;
};

// Gea paints one shadow per box: the first inset layer when there is one,
// otherwise the first outer layer.
ParsedBoxShadow parseBoxShadow(const std::string &value, int nodeId)
{
	ParsedBoxShadow out;
	out.color.r = 0;
	out.color.g = 0;
	out.color.b = 0;
	out.color.a = 255;
	out.color.valid = true;

	const std::string text = trimCssValue(value);
	const std::string lowerText = toLowerAscii(text);
	if (text.empty() || lowerText == "none") {
		out.valid = true;
		out.inset = false;
		out.color.a = 0;
		return out;
	}

	ParsedBoxShadow outer;
	for (const auto &rawLayer : splitTopLevel(text, ',')) {
		const auto tokens = splitFunctionAwareWords(rawLayer);
		bool inset = false;
		std::vector<std::string> lengths;
		ParsedCssColor color = out.color;
		for (const auto &token : tokens) {
			const std::string lower = toLowerAscii(trimCssValue(token));
			if (lower == "inset") {
				inset = true;
				continue;
			}
			if (isBoxShadowColorToken(token)) {
				const ParsedCssColor parsed = parseCssColor(firstColorToken(token));
				if (parsed.valid) color = parsed;
				continue;
			}
			if (lower == "outset") continue;
			lengths.push_back(token);
		}
		if (!inset && outer.valid) continue;
		ParsedBoxShadow &layer = inset ? out : outer;
		layer.valid = true;
		layer.inset = inset;
		layer.color = color;
		if (!lengths.empty()) layer.offsetX = parseLengthForNode(lengths[0], nodeId, LengthAxis::Horizontal);
		if (lengths.size() > 1) layer.offsetY = parseLengthForNode(lengths[1], nodeId, LengthAxis::Vertical);
		if (lengths.size() > 2) layer.blur = parseLengthForNode(lengths[2], nodeId, LengthAxis::None);
		if (lengths.size() > 3) layer.spread = parseLengthForNode(lengths[3], nodeId, LengthAxis::None);
		if (layer.blur < 0) layer.blur = 0;
		if (layer.blur > 96) layer.blur = 96;
		if (inset) return out;
	}
	if (outer.valid) return outer;

	out.valid = true;
	out.inset = false;
	out.color.a = 0;
	return out;
}

void applyBoxShadowValue(NodeHandle node, const std::string &value, StyleApplicationSource source)
{
	const ParsedBoxShadow shadow = parseBoxShadow(value, node.id());
	if (!shadow.valid || shadow.color.a == 0) {
		setStyleValue(node, Property::BoxShadowInset, 0, source);
		setStyleValue(node, Property::BoxShadowOffsetX, 0, source);
		setStyleValue(node, Property::BoxShadowOffsetY, 0, source);
		setStyleValue(node, Property::BoxShadowBlur, 0, source);
		setStyleValue(node, Property::BoxShadowSpread, 0, source);
		setStyleValue(node, Property::BoxShadowColor, 0, source);
		setStyleValue(node, Property::BoxShadowAlpha, 0, source);
		return;
	}
	setStyleValue(node, Property::BoxShadowOffsetX, shadow.offsetX, source);
	setStyleValue(node, Property::BoxShadowOffsetY, shadow.offsetY, source);
	setStyleValue(node, Property::BoxShadowBlur, shadow.blur, source);
	setStyleValue(node, Property::BoxShadowSpread, shadow.spread, source);
	setStyleValue(node, Property::BoxShadowColor, cssColorStyleValue(shadow.color), source);
	setStyleValue(node, Property::BoxShadowAlpha, shadow.color.a, source);
	setStyleValue(node, Property::BoxShadowInset, shadow.inset ? 1 : 0, source);
}

int numericLength(double value)
{
	return rawNumber(value);
}

int numericOpacity(double value)
{
	if (!std::isfinite(value)) return 0;
	if (value <= 1.0) value *= 255.0;
	if (value < 0.0) value = 0.0;
	if (value > 255.0) value = 255.0;
	return static_cast<int>(value + 0.5);
}

int numericRotateTenths(double degrees)
{
	if (!std::isfinite(degrees)) return 0;
	return static_cast<int>(degrees * 10.0 + (degrees >= 0 ? 0.5 : -0.5));
}

int numericScalePermille(double value)
{
	if (!std::isfinite(value)) return 1000;
	if (value < 0.0) value = 0.0;
	if (value > 16.0) value = 16.0;
	return static_cast<int>(value * 1000.0 + 0.5);
}

int parseRotateTenths(const std::string &value)
{
	const auto rotate = value.find("rotate(");
	const char *start = value.c_str();
	if (rotate != std::string::npos) start = value.c_str() + rotate + 7;
	double degrees = std::strtod(start, nullptr);
	if (value.find("rad", static_cast<std::size_t>(start - value.c_str())) != std::string::npos) {
		degrees = degrees * 180.0 / 3.14159265358979323846;
	}
	return numericRotateTenths(degrees);
}

double parseAngleDegrees(const std::string &value)
{
	char *end = nullptr;
	double degrees = std::strtod(value.c_str(), &end);
	const std::string unit = end ? trimCssValue(std::string(end)) : std::string();
	if (unit.rfind("rad", 0) == 0) degrees = degrees * 180.0 / 3.14159265358979323846;
	if (unit.rfind("turn", 0) == 0) degrees = degrees * 360.0;
	return degrees;
}

int parseScalePermille(const std::string &value)
{
	if (toLowerAscii(trimCssValue(value)) == "none") return 1000;
	const double scale = std::strtod(value.c_str(), nullptr);
	return roundToInt(scale * 1000.0);
}

struct IndividualRotation {
	int angle = 0;
	int x = 0, y = 0, z = 1000000;
};

bool parseFiniteCssNumber(const std::string &value, double &number, std::string &unit)
{
	char *end = nullptr;
	number = std::strtod(value.c_str(), &end);
	if (!end || end == value.c_str() || !std::isfinite(number)) return false;
	unit = toLowerAscii(trimCssValue(end));
	return true;
}

bool parseIndividualRotation(const std::string &raw, IndividualRotation &out)
{
	const std::string value = toLowerAscii(trimCssValue(raw));
	if (value == "none") return true;
	auto parts = splitWords(value);
	if (parts.size() != 1 && parts.size() != 2 && parts.size() != 4) return false;
	double degrees; std::string unit;
	// The axis and angle use CSS && grammar: either may come first.
	auto isAngle = [&](const std::string &token) {
		return parseFiniteCssNumber(token, degrees, unit) &&
		    (unit == "deg" || unit == "rad" || unit == "turn" || unit == "grad" || (unit.empty() && degrees == 0));
	};
	if (!isAngle(parts.back())) {
		if (parts.size() == 1 || !isAngle(parts.front())) return false;
		std::rotate(parts.begin(), parts.begin() + 1, parts.end());
	}
	if (unit == "rad") degrees *= 180.0 / 3.14159265358979323846;
	else if (unit == "turn") degrees *= 360;
	else if (unit == "grad") degrees *= 0.9;
	else if (unit != "deg" && !(unit.empty() && degrees == 0)) return false;
	if (!std::isfinite(degrees)) return false;
	if (std::abs(degrees) > 3276) degrees = std::fmod(degrees, 360.0);
	out.angle = numericRotateTenths(degrees);
	if (parts.size() == 2) {
		out.z = 0;
		if (parts[0] == "x") out.x = 1000000;
		else if (parts[0] == "y") out.y = 1000000;
		else if (parts[0] == "z") out.z = 1000000;
		else return false;
	} else if (parts.size() == 4) {
		double axis[3];
		for (int i = 0; i < 3; ++i)
			if (!parseFiniteCssNumber(parts[i], axis[i], unit) || !unit.empty()) return false;
		const double magnitude = std::max({std::abs(axis[0]), std::abs(axis[1]), std::abs(axis[2])});
		if (magnitude == 0) { out.angle = 0; return true; }
		out.x = roundToInt(axis[0] / magnitude * 1000000);
		out.y = roundToInt(axis[1] / magnitude * 1000000);
		out.z = roundToInt(axis[2] / magnitude * 1000000);
	}
	return true;
}

bool parseIndividualScale(const std::string &raw, int (&out)[3])
{
	const std::string value = toLowerAscii(trimCssValue(raw));
	out[0] = out[1] = out[2] = 1000;
	if (value == "none") return true;
	const auto parts = splitWords(value);
	if (parts.empty() || parts.size() > 3) return false;
	for (std::size_t i = 0; i < parts.size(); ++i) {
		double factor; std::string unit;
		if (!parseFiniteCssNumber(parts[i], factor, unit)) return false;
		if (unit == "%") factor /= 100;
		else if (!unit.empty()) return false;
		out[i] = roundToInt(std::clamp(factor * 1000, -32768.0, 32767.0));
	}
	if (parts.size() == 1) out[1] = out[0];
	return true;
}

// Accumulate rotations in CSS source order, then express the result in the
// renderer's existing Rx * Ry * Rz storage convention. No new per-node matrix
// allocation is needed. Canonical axis sequences retain authored full turns
// so existing per-axis animation tracks do not collapse equivalent endpoints.
struct TransformRotationProduct {
	double matrix[9] = {1,0,0,0,1,0,0,0,1};
	int count = 0;
	bool canonical = true;
	int lastAxis = -1;
	int canonicalAngles[3] = {};

	bool append(const std::string &name, const std::string &arg)
	{
		IndividualRotation rotation;
		std::string value = arg;
		if (name == "rotate3d") {
			const auto args = splitTopLevel(arg, ',');
			if (args.size() != 4) return false;
			for (int i = 0; i < 3; ++i) {
				double number; std::string unit;
				if (!parseFiniteCssNumber(trimCssValue(args[i]), number, unit) || !unit.empty()) return false;
			}
			value = args[0] + " " + args[1] + " " + args[2] + " " + args[3];
		} else {
			if (splitWords(arg).size() != 1) return false;
			if (name == "rotatex") value = "x " + arg;
			else if (name == "rotatey") value = "y " + arg;
			else if (name != "rotate" && name != "rotatez") return false;
		}
		if (!parseIndividualRotation(value, rotation)) return false;
		++count;
		const int axisCount = int(rotation.x != 0) + int(rotation.y != 0) + int(rotation.z != 0);
		const int axis = axisCount != 1 ? -1 : rotation.x ? 0 : rotation.y ? 1 : 2;
		if (axis < lastAxis || axis < 0) canonical = false;
		if (canonical) {
			const int sign = (axis == 0 ? rotation.x : axis == 1 ? rotation.y : rotation.z) < 0 ? -1 : 1;
			canonicalAngles[axis] += sign * rotation.angle;
			// The stored angles are signed 16-bit tenths. Reduce only when the
			// composed value exceeds that range, before narrowing can wrap it.
			if (canonicalAngles[axis] < -32768 || canonicalAngles[axis] > 32767)
				canonicalAngles[axis] %= 3600;
			lastAxis = axis;
		}
		double x = rotation.x, y = rotation.y, z = rotation.z;
		const double norm = std::sqrt(x*x + y*y + z*z);
		if (!norm || rotation.angle % 3600 == 0) return true;
		x /= norm; y /= norm; z /= norm;
		const double angle = rotation.angle * 3.14159265358979323846 / 1800;
		const double c = std::cos(angle), sine = std::sin(angle), t = 1-c;
		const double r[9] = {c+x*x*t, x*y*t-z*sine, x*z*t+y*sine,
		                    y*x*t+z*sine, c+y*y*t, y*z*t-x*sine,
		                    z*x*t-y*sine, z*y*t+x*sine, c+z*z*t};
		double product[9] = {};
		for (int row=0; row<3; ++row) for (int col=0; col<3; ++col)
			for (int k=0; k<3; ++k) product[row*3+col] += matrix[row*3+k]*r[k*3+col];
		std::copy(product, product+9, matrix);
		return true;
	}

	void angles(int &x, int &y, int &z) const
	{
		if (!count) return;
		if (canonical) {
			x = canonicalAngles[0]; y = canonicalAngles[1]; z = canonicalAngles[2];
			return;
		}
		const double sy = std::clamp(matrix[2], -1.0, 1.0);
		const double ry = std::asin(sy);
		const bool singular = std::abs(std::cos(ry)) < 1e-7;
		const double rx = singular ? std::atan2(matrix[7], matrix[4]) : std::atan2(-matrix[5], matrix[8]);
		const double rz = singular ? 0 : std::atan2(-matrix[1], matrix[0]);
		constexpr double degrees = 180 / 3.14159265358979323846;
		x = numericRotateTenths(rx*degrees); y = numericRotateTenths(ry*degrees); z = numericRotateTenths(rz*degrees);
	}
};

struct TransformComponents {
	int translateOuterAxes = 0;
	int rotateX = 0;
	int rotateY = 0;
	int rotateZ = 0;
	int translateX = 0;
	int translateY = 0;
	int translateZ = 0;
	int translateXPercent = 0;
	int translateYPercent = 0;
	int scaleX = 1000;
	int scaleY = 1000;
	int scaleZ = 1000;
	bool hasRotateX = false;
	bool hasRotateY = false;
	bool hasRotateZ = false;
	bool hasTranslateX = false;
	bool hasTranslateY = false;
	bool hasTranslateZ = false;
	bool hasScaleX = false;
	bool hasScaleY = false;
	bool hasScaleZ = false;
};

int multiplyScalePermille(int left, int right)
{
	const long long product = static_cast<long long>(left) * right;
	const long long rounded = (product + (product >= 0 ? 500 : -500)) / 1000;
	return static_cast<int>(std::clamp<long long>(rounded, -32768, 32767));
}

bool parseSimplePercentPermille(const std::string &raw, int &out)
{
	const std::string value = trimCssValue(raw);
	if (value.empty()) return false;
	char *end = nullptr;
	const double percent = std::strtod(value.c_str(), &end);
	if (end == value.c_str() || !end || *end != '%') return false;
	++end;
	while (*end != '\0' && static_cast<unsigned char>(*end) <= ' ') ++end;
	if (*end != '\0') return false;
	int permille = roundToInt(percent * 10.0);
	if (permille < -32768) permille = -32768;
	if (permille > 32767) permille = 32767;
	out = permille;
	return true;
}

void parseTranslateComponent(const std::string &value,
                             int nodeId,
                             LengthAxis axis,
                             int &length,
                             int &percent,
                             bool &hasValue)
{
	hasValue = true;
	if (parseSimplePercentPermille(value, percent)) {
		length = 0;
		return;
	}
	length = parseLengthForNode(value, nodeId, axis);
	percent = 0;
}

TransformComponents parseTransformComponents(const std::string &value, int nodeId)
{
#if GEA_RECPROF
	g_profXformCalls++;
	const int64_t _xt = recNow();
	struct XformTimer { int64_t s; ~XformTimer() { g_profXformUs += recNow() - s; } } _xformTimer{_xt};
#endif
	TransformComponents out;
	TransformRotationProduct rotations;
	std::size_t i = 0;
	while (i < value.size()) {
		while (i < value.size() && static_cast<unsigned char>(value[i]) <= ' ') ++i;
		const std::size_t nameStart = i;
		while (i < value.size() && (std::isalpha(static_cast<unsigned char>(value[i])) || value[i] == '3')) ++i;
		if (i == nameStart || i >= value.size() || value[i] != '(') {
			++i;
			continue;
		}
		const std::string name = toLowerAscii(value.substr(nameStart, i - nameStart));
		const std::size_t argStart = ++i;
		int depth = 1;
		while (i < value.size() && depth > 0) {
			if (value[i] == '(') depth++;
			else if (value[i] == ')') depth--;
			++i;
		}
		const std::string arg = value.substr(argStart, depth == 0 ? i - argStart - 1 : i - argStart);
		const auto args = splitTopLevel(arg, ',');
		const int axes = name == "translatex" ? 1 : name == "translatey" ? 2 : name == "translatez" ? 4 :
		    (name == "translate" || name == "translate3d") ? ((1 << std::min<std::size_t>(3, args.size())) - 1) : 0;
		out.translateOuterAxes = (out.translateOuterAxes & ~axes) |
		    (out.hasRotateX || out.hasRotateY || out.hasRotateZ ? 0 : axes);
		if (name == "rotate" || name == "rotatez" || name == "rotatex" || name == "rotatey" || name == "rotate3d") {
			if (rotations.append(name, arg)) {
				rotations.angles(out.rotateX, out.rotateY, out.rotateZ);
				out.hasRotateX = out.hasRotateY = out.hasRotateZ = true;
			}
		} else if (name == "translatex") {
			parseTranslateComponent(arg, nodeId, LengthAxis::Horizontal, out.translateX, out.translateXPercent, out.hasTranslateX);
		} else if (name == "translatey") {
			parseTranslateComponent(arg, nodeId, LengthAxis::Vertical, out.translateY, out.translateYPercent, out.hasTranslateY);
		} else if (name == "translatez") {
			out.translateZ = parseLengthForNode(arg, nodeId, LengthAxis::Horizontal);
			out.hasTranslateZ = true;
		} else if (name == "translate" || name == "translate3d") {
			if (!args.empty()) {
				parseTranslateComponent(args[0], nodeId, LengthAxis::Horizontal, out.translateX, out.translateXPercent, out.hasTranslateX);
			}
			if (args.size() > 1) {
				parseTranslateComponent(args[1], nodeId, LengthAxis::Vertical, out.translateY, out.translateYPercent, out.hasTranslateY);
			}
			if (args.size() > 2) {
				out.translateZ = parseLengthForNode(args[2], nodeId, LengthAxis::Horizontal);
				out.hasTranslateZ = true;
			}
		} else if (name == "scale") {
			const int sx = parseScalePermille(args.empty() ? arg : args[0]);
			const int sy = parseScalePermille(args.size() > 1 ? args[1] : (args.empty() ? arg : args[0]));
			out.scaleX = multiplyScalePermille(out.scaleX, sx);
			out.scaleY = multiplyScalePermille(out.scaleY, sy);
			out.hasScaleX = true;
			out.hasScaleY = true;
		} else if (name == "scale3d") {
			if (args.size() == 3) {
				out.scaleX = multiplyScalePermille(out.scaleX, parseScalePermille(args[0]));
				out.scaleY = multiplyScalePermille(out.scaleY, parseScalePermille(args[1]));
				out.scaleZ = multiplyScalePermille(out.scaleZ, parseScalePermille(args[2]));
				out.hasScaleX = out.hasScaleY = out.hasScaleZ = true;
			}
		} else if (name == "scalex") {
			out.scaleX = multiplyScalePermille(out.scaleX, parseScalePermille(arg));
			out.hasScaleX = true;
		} else if (name == "scaley") {
			out.scaleY = multiplyScalePermille(out.scaleY, parseScalePermille(arg));
			out.hasScaleY = true;
		} else if (name == "scalez") {
			out.scaleZ = multiplyScalePermille(out.scaleZ, parseScalePermille(arg));
			out.hasScaleZ = true;
		}
	}
	return out;
}

bool parseCompiledLengthSpec(const std::string &raw, CssLengthSpec &out, bool allowAuto);

int parseOriginPart(const std::string &part, int fallback)
{
	if (part.empty()) return fallback;
	if (part == "left" || part == "top") return 0;
	if (part == "center") return 500;
	if (part == "right" || part == "bottom") return 1000;
	char *end = nullptr;
	double v = std::strtod(part.c_str(), &end);
	if (part.find('%') != std::string::npos) return static_cast<int>(v * 10.0 + (v >= 0.0 ? 0.5 : -0.5));
	if (end != part.c_str() && std::strcmp(end, "px") == 0 && std::isfinite(v)) {
		return absoluteOriginPixels(parseLengthForNode(part, -1, LengthAxis::Horizontal));
	}
	// Zero lengths, including unitless CSS zero, have the same origin as 0%.
	// Validate the length suffix so an unrecognized token is not treated as 0.
	if (v == 0.0 && end != part.c_str()) {
		CssLengthSpec zero;
		if (parseCompiledLengthSpec(part, zero, false)) return 0;
	}
	return fallback;
}

std::vector<std::string> splitWords(const std::string &value)
{
	std::vector<std::string> out;
	std::size_t i = 0;
	while (i < value.size()) {
		while (i < value.size() && static_cast<unsigned char>(value[i]) <= ' ') ++i;
		const std::size_t start = i;
		int depth = 0;
		while (i < value.size()) {
			const char c = value[i];
			if (c == '(') depth++;
			else if (c == ')' && depth > 0) depth--;
			else if (static_cast<unsigned char>(c) <= ' ' && depth == 0) break;
			++i;
		}
		if (i > start) out.push_back(value.substr(start, i - start));
	}
	return out;
}

struct BoxLengths {
	int top = 0;
	int right = 0;
	int bottom = 0;
	int left = 0;
};

BoxLengths parseBoxLengths(const std::string &value, int nodeId = -1)
{
	const auto parts = splitWords(value);
	if (parts.empty()) return {};
	const int first = parseLengthForNode(parts[0], nodeId, LengthAxis::Vertical);
	const int second = parts.size() > 1 ? parseLengthForNode(parts[1], nodeId, LengthAxis::Horizontal) : first;
	const int third = parts.size() > 2 ? parseLengthForNode(parts[2], nodeId, LengthAxis::Vertical) : first;
	const int fourth = parts.size() > 3 ? parseLengthForNode(parts[3], nodeId, LengthAxis::Horizontal) : second;
	return {first, second, third, fourth};
}

bool hasDynamicCssValue(const std::string &value)
{
	const std::string lower = toLowerAscii(value);
	return lower.find("var(") != std::string::npos ||
	       lower.find("calc(") != std::string::npos ||
	       lower.find("min(") != std::string::npos ||
	       lower.find("max(") != std::string::npos ||
	       lower.find("clamp(") != std::string::npos;
}

bool parseCompiledLengthSpec(const std::string &raw, CssLengthSpec &out, bool allowAuto = false);
bool compileLengthExpressionSpec(const std::string &raw, CssLengthSpec &out);
int resolveCompiledLengthForNode(const CssLengthSpec &length, int nodeId, LengthAxis axis, int depth = 0);
ResolvedCssLength resolveCompiledLengthForNodeDetailed(const CssLengthSpec &length, int nodeId, LengthAxis axis, int depth = 0);
double resolveCompiledLengthPixels(const CssLengthSpec &length, int nodeId, LengthAxis axis, int depth = 0);

std::uint16_t storeCompiledCssLengthExpression(const CssLengthExpression &expression)
{
	auto &list = compiledCssLengthExpressions();
	if (list.size() >= kNoCompiledCssLengthExpression) return kNoCompiledCssLengthExpression;
	list.push_back(expression);
	return static_cast<std::uint16_t>(list.size() - 1);
}

bool storeCompiledCssLengthExpressionSpec(const CssLengthExpression &expression, CssLengthSpec &out)
{
	const std::uint16_t handle = storeCompiledCssLengthExpression(expression);
	if (handle == kNoCompiledCssLengthExpression) return false;
	out.unit = CssLengthUnit::Expression;
	out.value = static_cast<float>(handle);
	return true;
}

bool compileVarLengthSpec(const std::string &raw, CssLengthSpec &out)
{
	const std::string text = trimCssValue(raw);
	const std::string lower = toLowerAscii(text);
	if (!startsWith(lower, "var(") || text.empty() || text.back() != ')') return false;
	const std::size_t open = text.find('(');
	if (open == std::string::npos || open + 1 >= text.size()) return false;
	const std::string inner = text.substr(open + 1, text.size() - open - 2);
	const auto parts = splitTopLevel(inner, ',');
	if (parts.empty()) return false;
	const std::string name = trimCssValue(parts[0]);
	if (name.rfind("--", 0) != 0) return false;
	CssLengthExpression expression;
	expression.kind = CssLengthExpressionKind::Var;
	expression.nameAtom = internCssAtom(name);
	if (parts.size() > 1) {
		if (!parseCompiledLengthSpec(parts[1], expression.a)) return false;
		expression.hasFallback = 1;
	}
	return storeCompiledCssLengthExpressionSpec(expression, out);
}

bool parseCompiledLengthSpec(const std::string &raw, CssLengthSpec &out, bool allowAuto)
{
	const std::string value = toLowerAscii(trimCssValue(raw));
	if (value.empty()) return false;
	if (value == "auto") {
		if (!allowAuto) return false;
		out.unit = CssLengthUnit::Auto;
		out.value = 0.0f;
		return true;
	}
	if (startsWith(value, "var(")) return compileVarLengthSpec(raw, out);
	if (startsWith(value, "calc(") || startsWith(value, "min(") ||
	    startsWith(value, "max(") || startsWith(value, "clamp("))
		return compileLengthExpressionSpec(raw, out);
	char *end = nullptr;
	const double parsed = std::strtod(value.c_str(), &end);
	if (end == value.c_str()) return false;
	const std::string unit = end ? trimCssValue(std::string(end)) : std::string();
	if (unit.empty()) out.unit = CssLengthUnit::Raw;
	else if (unit == "px") out.unit = CssLengthUnit::Px;
	else if (unit == "%") out.unit = CssLengthUnit::Percent;
	else if (unit == "vw") out.unit = CssLengthUnit::Vw;
	else if (unit == "vh") out.unit = CssLengthUnit::Vh;
	else if (unit == "vmin") out.unit = CssLengthUnit::Vmin;
	else if (unit == "vmax") out.unit = CssLengthUnit::Vmax;
	else if (unit == "dvw") out.unit = CssLengthUnit::Dvw;
	else if (unit == "dvh") out.unit = CssLengthUnit::Dvh;
	else if (unit == "ch" || unit == "em" || unit == "rem" || unit == "lh" || unit == "rlh") {
		// Font-relative dimensions retain a compiled expression through layout:
		// font declarations may occur later and can change after mounting.
		CssLengthExpression expression;
		expression.a = {static_cast<float>(parsed), unit == "ch" ? CssLengthUnit::Ch : unit == "em" ? CssLengthUnit::Em :
		    unit == "rem" ? CssLengthUnit::Rem : unit == "lh" ? CssLengthUnit::Lh : CssLengthUnit::Rlh};
		expression.b = {0.0f, CssLengthUnit::Px};
		return storeCompiledCssLengthExpressionSpec(expression, out);
	}
	else return false;
	out.value = static_cast<float>(parsed);
	return true;
}

bool parseCompiledCalcExpression(const std::string &expr, CssLengthSpec &out)
{
	const std::string text = trimCssValue(expr);
	const std::size_t split = calcOperatorSplit(text);
	if (split == std::string::npos) {
		if (text.size() > 1 && text.front() == '(' && text.back() == ')') return parseCompiledCalcExpression(text.substr(1, text.size() - 2), out);
		return parseCompiledLengthSpec(text, out);
	}
	const char op = text[split];
	const std::string left = text.substr(0, split), right = text.substr(split + 1);
	CssLengthExpression expression;
	if (op == '+' || op == '-') {
		if (!parseCompiledCalcExpression(left, expression.a) || !parseCompiledCalcExpression(right, expression.b)) return false;
		expression.kind = op == '+' ? CssLengthExpressionKind::Add : CssLengthExpressionKind::Subtract;
	} else {
		// A product takes its number on either side; a quotient divides by one.
		double scalar = 0.0;
		if (op == '*' && calcNumber(left, scalar)) {
			if (!parseCompiledCalcExpression(right, expression.a)) return false;
		} else if (!calcNumber(right, scalar) || !parseCompiledCalcExpression(left, expression.a)) {
			return false;
		}
		expression.scalar = static_cast<float>(scalar);
		expression.kind = op == '/' ? CssLengthExpressionKind::Divide : CssLengthExpressionKind::Multiply;
	}
	return storeCompiledCssLengthExpressionSpec(expression, out);
}

bool compileLengthExpressionSpec(const std::string &raw, CssLengthSpec &out)
{
	const std::string text = trimCssValue(raw);
	const std::string lower = toLowerAscii(text);
	if (startsWith(lower, "calc(")) return parseCompiledCalcExpression(functionInner(text, "calc"), out);
	if (startsWith(lower, "min(") || startsWith(lower, "max(")) {
		const bool isMin = startsWith(lower, "min(");
		const auto parts = splitTopLevel(functionInner(text, isMin ? "min" : "max"), ',');
		if (parts.empty()) return false;
		CssLengthSpec current;
		if (!parseCompiledLengthSpec(parts[0], current)) return false;
		for (std::size_t i = 1; i < parts.size(); ++i) {
			CssLengthExpression expression;
			expression.kind = isMin ? CssLengthExpressionKind::Min : CssLengthExpressionKind::Max;
			expression.a = current;
			if (!parseCompiledLengthSpec(parts[i], expression.b)) return false;
			if (!storeCompiledCssLengthExpressionSpec(expression, current)) return false;
		}
		out = current;
		return true;
	}
	if (startsWith(lower, "clamp(")) {
		const auto parts = splitTopLevel(functionInner(text, "clamp"), ',');
		if (parts.size() < 3) return false;
		CssLengthExpression expression;
		expression.kind = CssLengthExpressionKind::Clamp;
		if (!parseCompiledLengthSpec(parts[0], expression.a)) return false;
		if (!parseCompiledLengthSpec(parts[1], expression.b)) return false;
		if (!parseCompiledLengthSpec(parts[2], expression.c)) return false;
		return storeCompiledCssLengthExpressionSpec(expression, out);
	}
	return false;
}

const CssLengthSpec *cachedCompiledCssLengthSpec(const std::string &raw)
{
	const std::string key = trimCssValue(raw);
	if (key.empty()) return nullptr;
	auto &cache = compiledCssLengthCache();
	const auto it = cache.find(key);
	if (it != cache.end()) return &it->second;
	CssLengthSpec spec;
	if (!parseCompiledLengthSpec(key, spec)) return nullptr;
	const auto inserted = cache.emplace(key, spec);
	return &inserted.first->second;
}

ResolvedCssLength resolveCustomPropertyLengthForNode(const std::string &raw, int nodeId, LengthAxis axis, int depth)
{
	if (depth > 8) return {0, false, false};
	if (const CssLengthSpec *compiled = cachedCompiledCssLengthSpec(raw))
		return resolveCompiledLengthForNodeDetailed(*compiled, nodeId, axis, depth + 1);
	return {static_cast<double>(parseLengthForNode(raw, nodeId, axis)), false, false};
}

bool compiledLengthSpecHasCustomRuntimeInputs(const CssLengthSpec &length, int depth);

bool compiledLengthExpressionHasCustomRuntimeInputs(const CssLengthExpression &expression, int depth)
{
	if (depth > 8) return true;
	if (expression.kind == CssLengthExpressionKind::Var) return true;
	if (compiledLengthSpecHasCustomRuntimeInputs(expression.a, depth + 1)) return true;
	switch (expression.kind) {
	case CssLengthExpressionKind::Add:
	case CssLengthExpressionKind::Subtract:
	case CssLengthExpressionKind::Min:
	case CssLengthExpressionKind::Max:
		return compiledLengthSpecHasCustomRuntimeInputs(expression.b, depth + 1);
	case CssLengthExpressionKind::Clamp:
		return compiledLengthSpecHasCustomRuntimeInputs(expression.b, depth + 1) ||
		       compiledLengthSpecHasCustomRuntimeInputs(expression.c, depth + 1);
	case CssLengthExpressionKind::Multiply:
	case CssLengthExpressionKind::Divide:
		return false;
	case CssLengthExpressionKind::Var:
		return true;
	}
	return true;
}

bool compiledLengthSpecHasCustomRuntimeInputs(const CssLengthSpec &length, int depth)
{
	if (depth > 8) return true;
	if (length.unit == CssLengthUnit::Percent || length.unit == CssLengthUnit::Ch || length.unit == CssLengthUnit::Em || length.unit == CssLengthUnit::Rem ||
	    length.unit == CssLengthUnit::Lh || length.unit == CssLengthUnit::Rlh) return true;
	if (length.unit != CssLengthUnit::Expression) return false;
	const auto &list = compiledCssLengthExpressions();
	const std::uint16_t handle = static_cast<std::uint16_t>(length.value);
	if (handle >= list.size()) return true;
	return compiledLengthExpressionHasCustomRuntimeInputs(list[handle], depth + 1);
}

// Trace late inputs through expressions and custom-property substitutions.
// Percentage dimensions need their containing block; ch dimensions need the
// final font. Pure percentages still use the dedicated percentage slot.
bool lengthDependsOnInput(const CssLengthSpec &length, int nodeId, CssLengthUnit input, int depth = 0)
{
	if (depth > 8) return false;
	if (length.unit == input) return true;
	if (length.unit != CssLengthUnit::Expression) return false;
	const auto &list = compiledCssLengthExpressions();
	const auto handle = static_cast<std::uint16_t>(length.value);
	if (handle >= list.size()) return false;
	const CssLengthExpression expression = list[handle];
	if (expression.kind == CssLengthExpressionKind::Var) {
		if (const NodeCustomProperty *entry = lookupCustomPropertyEntry(nodeId, expression.nameAtom)) {
			CssLengthSpec spec;
			if (entry->hasLength()) {
				spec.value = entry->lengthValue;
				spec.unit = static_cast<CssLengthUnit>(entry->lengthUnit);
			} else if (!parseCompiledLengthSpec(*entry->value, spec)) return false;
			return lengthDependsOnInput(spec, nodeId, input, depth + 1);
		}
		return expression.hasFallback && lengthDependsOnInput(expression.a, nodeId, input, depth + 1);
	}
	if (lengthDependsOnInput(expression.a, nodeId, input, depth + 1)) return true;
	if (expression.kind == CssLengthExpressionKind::Multiply || expression.kind == CssLengthExpressionKind::Divide)
		return false;
	return lengthDependsOnInput(expression.b, nodeId, input, depth + 1) ||
	       (expression.kind == CssLengthExpressionKind::Clamp &&
	        lengthDependsOnInput(expression.c, nodeId, input, depth + 1));
}

bool lengthDependsOnFont(const CssLengthSpec &length, int nodeId)
{
	return lengthDependsOnInput(length, nodeId, CssLengthUnit::Ch) ||
	       lengthDependsOnInput(length, nodeId, CssLengthUnit::Em) ||
	       lengthDependsOnInput(length, nodeId, CssLengthUnit::Rem) ||
	       lengthDependsOnInput(length, nodeId, CssLengthUnit::Lh) ||
	       lengthDependsOnInput(length, nodeId, CssLengthUnit::Rlh);
}

bool lengthNeedsLayout(const CssLengthSpec &length, int nodeId)
{
	return lengthDependsOnInput(length, nodeId, CssLengthUnit::Percent) ||
	       lengthDependsOnFont(length, nodeId);
}

bool tryPreResolveStaticCustomLengthSpec(const CssLengthSpec &length, int nodeId, CssLengthSpec &out)
{
	if (length.unit != CssLengthUnit::Expression) return false;
	if (compiledLengthSpecHasCustomRuntimeInputs(length, 0)) return false;
	const ResolvedCssLength resolved = resolveCompiledLengthForNodeDetailed(length, nodeId, LengthAxis::None);
	if (resolved.isPercent || resolved.isAuto) return false;
	out.unit = CssLengthUnit::Raw;
	out.value = static_cast<float>(resolved.value);
	return true;
}

ResolvedCssLength resolveCompiledLengthExpressionForNode(const CssLengthExpression &expression,
                                                         int nodeId,
                                                         LengthAxis axis,
                                                         int depth);

bool tryResolveStaticLengthExpressionCached(std::uint16_t handle,
                                            const CssLengthExpression &expression,
                                            int nodeId,
                                            LengthAxis axis,
                                            int depth,
                                            ResolvedCssLength &out)
{
	auto &cache = staticLengthExpressionResolutionCache();
	if (cache.size() <= handle) cache.resize(static_cast<std::size_t>(handle) + 1);
	StaticLengthExpressionResolution &entry = cache[handle];
	if (entry.status == 0) {
		CssLengthSpec spec;
		spec.unit = CssLengthUnit::Expression;
		spec.value = static_cast<float>(handle);
		entry.status = compiledLengthSpecHasCustomRuntimeInputs(spec, 0) ? 1 : 2;
	}
	if (entry.status != 2) return false;
	if (entry.valid) {
		out = entry.value;
		return true;
	}
	entry.value = resolveCompiledLengthExpressionForNode(expression, nodeId, axis, depth);
	entry.valid = 1;
	out = entry.value;
	return true;
}

bool tryResolveDynamicLengthExpressionCached(std::uint16_t handle,
                                             int nodeId,
                                             LengthAxis axis,
                                             ResolvedCssLength &out)
{
	for (const DynamicLengthExpressionResolution &entry : dynamicLengthExpressionResolutionCache()) {
		if (!entry.valid ||
		    entry.handle != handle ||
		    entry.nodeId != nodeId ||
		    entry.basis != percentBasisForNode(nodeId, axis) ||
		    entry.axis != static_cast<std::uint8_t>(axis))
			continue;
		out = entry.value;
		return true;
	}
	return false;
}

void storeDynamicLengthExpressionCached(std::uint16_t handle,
                                        int nodeId,
                                        LengthAxis axis,
                                        ResolvedCssLength value)
{
	if (handle == kNoCompiledCssLengthExpression || nodeId < 0) return;
	std::uint8_t &cursor = dynamicLengthExpressionResolutionCacheCursor();
	DynamicLengthExpressionResolution &entry = dynamicLengthExpressionResolutionCache()[cursor];
	entry.value = value;
	entry.handle = handle;
	entry.nodeId = static_cast<std::int16_t>(std::min(nodeId, 32767));
	entry.basis = percentBasisForNode(nodeId, axis);
	entry.axis = static_cast<std::uint8_t>(axis);
	entry.valid = 1;
	cursor = static_cast<std::uint8_t>((cursor + 1) % kDynamicLengthExpressionResolutionCacheSize);
}

ResolvedCssLength resolveCompiledLengthExpressionForNode(const CssLengthExpression &expression,
                                                         int nodeId,
                                                         LengthAxis axis,
                                                         int depth)
{
	if (expression.kind == CssLengthExpressionKind::Var) {
		if (const NodeCustomProperty *entry = lookupCustomPropertyEntry(nodeId, expression.nameAtom)) {
			if (entry->hasLength()) {
				CssLengthSpec spec;
				spec.value = entry->lengthValue;
				spec.unit = static_cast<CssLengthUnit>(entry->lengthUnit);
				return resolveCompiledLengthForNodeDetailed(spec, nodeId, axis, depth + 1);
			}
			return resolveCustomPropertyLengthForNode(*entry->value, nodeId, axis, depth + 1);
		}
		if (expression.hasFallback)
			return resolveCompiledLengthForNodeDetailed(expression.a, nodeId, axis, depth + 1);
		return {0, false, false};
	}
	// A percent-homogeneous calc() -- `calc(50% - 1.2%)` -- IS a percentage. Resolving
	// it to px here uses percentBasisForNode() at style-apply time, which falls back to
	// the VIEWPORT whenever the node has no parent yet. Report it as a percent (permille)
	// so the caller can store it in the *Percent companion and let LAYOUT resolve it
	// against the real containing block, exactly as a bare `50%` already does.
	{
		const ResolvedCssLength da = resolveCompiledLengthForNodeDetailed(expression.a, nodeId, axis, depth + 1);
		if (da.isPercent && (expression.kind == CssLengthExpressionKind::Add ||
		                     expression.kind == CssLengthExpressionKind::Subtract)) {
			const ResolvedCssLength db =
			    resolveCompiledLengthForNodeDetailed(expression.b, nodeId, axis, depth + 1);
			if (db.isPercent)
				return {expression.kind == CssLengthExpressionKind::Add ? da.value + db.value
				                                                       : da.value - db.value,
				        true, false};
		}
	}
	const double a = resolveCompiledLengthPixels(expression.a, nodeId, axis, depth + 1);
	switch (expression.kind) {
	case CssLengthExpressionKind::Add:
		return {a + resolveCompiledLengthPixels(expression.b, nodeId, axis, depth + 1), false, false};
	case CssLengthExpressionKind::Subtract:
		return {a - resolveCompiledLengthPixels(expression.b, nodeId, axis, depth + 1), false, false};
	case CssLengthExpressionKind::Multiply:
		return {a * static_cast<double>(expression.scalar), false, false};
	case CssLengthExpressionKind::Divide:
		return {expression.scalar == 0.0f
		            ? 0
		            : a / static_cast<double>(expression.scalar),
		        false,
		        false};
	case CssLengthExpressionKind::Min:
		return {std::min(a, resolveCompiledLengthPixels(expression.b, nodeId, axis, depth + 1)), false, false};
	case CssLengthExpressionKind::Max:
		return {std::max(a, resolveCompiledLengthPixels(expression.b, nodeId, axis, depth + 1)), false, false};
	case CssLengthExpressionKind::Clamp: {
		const double preferred = resolveCompiledLengthPixels(expression.b, nodeId, axis, depth + 1);
		const double maxValue = resolveCompiledLengthPixels(expression.c, nodeId, axis, depth + 1);
		return {std::max(a, std::min(preferred, maxValue)), false, false};
	}
	case CssLengthExpressionKind::Var:
		return {0, false, false};
	}
	return {0, false, false};
}

ResolvedCssLength resolveCompiledLengthForNodeDetailed(const CssLengthSpec &length, int nodeId, LengthAxis axis, int depth)
{
	const double value = static_cast<double>(length.value);
	switch (length.unit) {
	case CssLengthUnit::Raw:
		return {value, false, false};
	case CssLengthUnit::Px:
		return {value * g_device_pixel_ratio, false, false};
	case CssLengthUnit::Ch:
		return {value * zeroAdvanceForNode(nodeId), false, false};
	case CssLengthUnit::Em:
		return {value * currentFontSizeForNode(fontMetricBasisNode(nodeId)), false, false};
	case CssLengthUnit::Rem:
		return {value * rootFontSizeForNode(nodeId), false, false};
	case CssLengthUnit::Lh:
		return {value * lineHeightForLength(nodeId, false), false, false};
	case CssLengthUnit::Rlh:
		return {value * lineHeightForLength(nodeId, true), false, false};
	case CssLengthUnit::Percent:
		return {value * 10.0, true, false};
	case CssLengthUnit::Vw:
	case CssLengthUnit::Dvw:
		return {g_viewport_width > 0 ? value * g_viewport_width / 100.0 : 0, false, false};
	case CssLengthUnit::Vh:
	case CssLengthUnit::Dvh:
		return {g_viewport_height > 0 ? value * g_viewport_height / 100.0 : 0, false, false};
	case CssLengthUnit::Vmin:
		return {g_viewport_width > 0 && g_viewport_height > 0
		            ? value * std::min(g_viewport_width, g_viewport_height) / 100.0
		            : 0,
		        false,
		        false};
	case CssLengthUnit::Vmax:
		return {g_viewport_width > 0 && g_viewport_height > 0
		            ? value * std::max(g_viewport_width, g_viewport_height) / 100.0
		            : 0,
		        false,
		        false};
	case CssLengthUnit::Auto:
		return {kUnset, false, true};
	case CssLengthUnit::Expression:
		break;
	case CssLengthUnit::Invalid:
		return {0, false, false};
	}

	if (depth > 8) return {0, false, false};
	const auto &list = compiledCssLengthExpressions();
	const std::uint16_t handle = static_cast<std::uint16_t>(value);
	if (handle >= list.size()) return {0, false, false};
	const CssLengthExpression &expression = list[handle];
	ResolvedCssLength cached;
	if (tryResolveStaticLengthExpressionCached(handle, expression, nodeId, axis, depth, cached)) return cached;
	// The ordinary dynamic cache keys containing-block dimensions. Font metrics
	// are another dependency, so never reuse that cache for font-relative input.
	const bool fontRelative = g_fontSizeBasisNode >= 0 || lengthDependsOnFont(length, nodeId);
	if (!fontRelative && tryResolveDynamicLengthExpressionCached(handle, nodeId, axis, cached)) return cached;
	ResolvedCssLength resolved = resolveCompiledLengthExpressionForNode(expression, nodeId, axis, depth);
	if (!fontRelative) storeDynamicLengthExpressionCached(handle, nodeId, axis, resolved);
	return resolved;
}

double resolveCompiledLengthPixels(const CssLengthSpec &length, int nodeId, LengthAxis axis, int depth)
{
	const ResolvedCssLength resolved = resolveCompiledLengthForNodeDetailed(length, nodeId, axis, depth);
	if (resolved.isPercent) {
		const int basis = g_fontSizeBasisNode >= 0 ? currentFontSizeForNode(fontMetricBasisNode(nodeId)) : percentBasisForNode(nodeId, axis);
		return resolved.value * basis / 1000.0;
	}
	return resolved.value;
}

int resolveCompiledLengthForNode(const CssLengthSpec &length, int nodeId, LengthAxis axis, int depth)
{
	return roundToInt(resolveCompiledLengthPixels(length, nodeId, axis, depth));
}

bool isNegativeLengthLiteral(const std::string &value)
{
	// strtod accepts leading whitespace and a signed numeric token, but not a
	// function name. Negative results of calc() are clamped, not rejected here.
	return std::strtod(value.c_str(), nullptr) < 0.0;
}

int resolveBorderWidth(const CssLengthSpec &length, int nodeId)
{
	// Negative literals are invalid declarations; negative calculations clamp to
	// the property's nonnegative range before device-pixel snapping.
	if ((length.unit != CssLengthUnit::Expression && length.value < 0) ||
	    lengthDependsOnInput(length, nodeId, CssLengthUnit::Percent)) return -1;
	return snapBorderWidth(resolveCompiledLengthPixels(length, nodeId, LengthAxis::None));
}

int parseBorderWidth(const std::string &raw, int nodeId)
{
	if (isNegativeLengthLiteral(raw)) return -1;
	const CssLengthSpec *length = cachedCompiledCssLengthSpec(raw);
	return length ? resolveBorderWidth(*length, nodeId) : -1;
}

int resolveFontSizeLength(const CssLengthSpec &length, int nodeId)
{
	const int previous = g_fontSizeBasisNode;
	g_fontSizeBasisNode = nodeId;
	const int value = resolveCompiledLengthForNode(length, nodeId, LengthAxis::Vertical);
	g_fontSizeBasisNode = previous;
	return value;
}

bool compileBoxLengthSpecs(const std::string &value, CssCompiledValue &compiled, bool allowAuto = false)
{
	const auto parts = splitWords(value);
	if (parts.empty() || parts.size() > 4) return false;
	CssLengthSpec first;
	if (!parseCompiledLengthSpec(parts[0], first, allowAuto)) return false;
	CssLengthSpec second = first;
	CssLengthSpec third = first;
	CssLengthSpec fourth = second;
	if (parts.size() > 1 && !parseCompiledLengthSpec(parts[1], second, allowAuto)) return false;
	if (parts.size() > 2 && !parseCompiledLengthSpec(parts[2], third, allowAuto)) return false;
	if (parts.size() > 3 && !parseCompiledLengthSpec(parts[3], fourth, allowAuto)) return false;
	if (parts.size() <= 2) third = first;
	if (parts.size() <= 3) fourth = second;
	compiled.lengths[0] = first;
	compiled.lengths[1] = second;
	compiled.lengths[2] = third;
	compiled.lengths[3] = fourth;
	return true;
}

bool compileSimpleColor(const std::string &value, CssCompiledValue &compiled)
{
	const std::string text = trimCssValue(value);
	const std::string lower = toLowerAscii(text);
	if (lower.empty() || lower.find("gradient(") != std::string::npos || lower.find("var(") != std::string::npos)
		return false;
	const ParsedCssColor color = parseCssColor(firstColorToken(text));
	if (!color.valid) return false;
	compiled.values[0] = static_cast<std::int32_t>(cssColorStyleValue(color));
	compiled.values[1] = static_cast<std::int32_t>(cssColorNative(color));
	compiled.values[2] = color.a;
	return true;
}

bool compileColorVarValue(const std::string &value, CssCompiledValue &compiled)
{
	const std::string text = trimCssValue(value);
	const std::string lower = toLowerAscii(text);
	if (!startsWith(lower, "var(") || text.empty() || text.back() != ')') return false;
	const std::size_t open = text.find('(');
	if (open == std::string::npos || open + 1 >= text.size()) return false;
	const auto parts = splitTopLevel(text.substr(open + 1, text.size() - open - 2), ',');
	if (parts.empty()) return false;
	const std::string name = trimCssValue(parts[0]);
	if (name.rfind("--", 0) != 0) return false;
	compiled.values[0] = static_cast<std::int32_t>(internCssAtom(name));
	compiled.aux = 0;
	if (parts.size() > 1) {
		const CachedCssColor fallback = cachedCssColorForValue(parts[1]);
		if (!fallback.valid) return false;
		compiled.values[1] = fallback.styleColor;
		compiled.values[2] = fallback.nativeColor;
		compiled.values[3] = fallback.alpha;
		compiled.aux = 1;
	}
	return true;
}

struct CompiledCssColorRef {
	CachedCssColor color;
	CssAtomId atom = kInvalidCssAtom;
	std::uint8_t hasFallback = 0;
	bool valid = false;
};

bool compileDirectColorVarRef(const std::string &value, CssAtomId &atom, CachedCssColor &fallback, std::uint8_t &hasFallback)
{
	const std::string text = trimCssValue(value);
	const std::string lower = toLowerAscii(text);
	if (!startsWith(lower, "var(") || text.empty() || text.back() != ')') return false;
	const std::size_t open = text.find('(');
	if (open == std::string::npos || open + 1 >= text.size()) return false;
	const auto parts = splitTopLevel(text.substr(open + 1, text.size() - open - 2), ',');
	if (parts.empty()) return false;
	const std::string name = trimCssValue(parts[0]);
	if (name.rfind("--", 0) != 0) return false;
	atom = internCssAtom(name);
	hasFallback = 0;
	fallback = {};
	if (parts.size() > 1) {
		fallback = cachedCssColorForValue(parts[1]);
		if (!fallback.valid) return false;
		hasFallback = 1;
	}
	return true;
}

bool compileGradientColorStopRef(const std::string &stop, CompiledCssColorRef &out)
{
	const std::string token = gradientColorTokenForStop(stop);
	if (token.empty()) return false;
	const std::string lower = toLowerAscii(trimCssValue(token));
	if (startsWith(lower, "var(")) {
		if (!compileDirectColorVarRef(token, out.atom, out.color, out.hasFallback)) return false;
		out.valid = true;
		return true;
	}
	const CachedCssColor color = cachedCssColorForValue(token);
	if (!color.valid) return false;
	out.color = color;
	out.valid = true;
	return true;
}

void setCompiledLinearGradientFrom(CssCompiledLinearGradient &gradient, const CompiledCssColorRef &color)
{
	gradient.fromStyleColor = color.color.styleColor;
	gradient.fromNativeColor = static_cast<style_color_t>(color.color.nativeColor);
	gradient.fromAlpha = color.hasFallback || color.atom == kInvalidCssAtom ? color.color.alpha : 255;
	gradient.fromColorAtom = color.atom;
	gradient.fromColorHasFallback = color.hasFallback;
}

void setCompiledLinearGradientMid(CssCompiledLinearGradient &gradient, const CompiledCssColorRef &color)
{
	gradient.midNativeColor = static_cast<style_color_t>(color.color.nativeColor);
	gradient.midAlpha = color.hasFallback || color.atom == kInvalidCssAtom ? color.color.alpha : 255;
	gradient.midColorAtom = color.atom;
	gradient.midColorHasFallback = color.hasFallback;
}

void setCompiledLinearGradientTo(CssCompiledLinearGradient &gradient, const CompiledCssColorRef &color)
{
	gradient.toNativeColor = static_cast<style_color_t>(color.color.nativeColor);
	gradient.toAlpha = color.hasFallback || color.atom == kInvalidCssAtom ? color.color.alpha : 255;
	gradient.toColorAtom = color.atom;
	gradient.toColorHasFallback = color.hasFallback;
}

bool compileLineHeightValue(const std::string &value, CssCompiledValue &compiled)
{
	const std::string text = trimCssValue(value);
	if (text.empty()) return false;
	const std::string lower = toLowerAscii(text);
	if (lower == "normal") {
		compiled.aux = 0;
		return true;
	}
	char *end = nullptr;
	const double scalar = std::strtod(text.c_str(), &end);
	if (end && end != text.c_str()) {
		while (*end == ' ') ++end;
		if (*end == '\0') {
			compiled.aux = 1;
			compiled.lengths[0].value = static_cast<float>(scalar);
			compiled.lengths[0].unit = CssLengthUnit::Raw;
			return true;
		}
		if (end[0] == '%' && end[1] == '\0') {
			compiled.aux = 2;
			compiled.lengths[0].value = static_cast<float>(scalar);
			compiled.lengths[0].unit = CssLengthUnit::Percent;
			return true;
		}
	}
	if (!parseCompiledLengthSpec(text, compiled.lengths[0])) return false;
	compiled.aux = 3;
	return true;
}

bool compileRightFadeMaskWidthValue(const std::string &rawValue, CssCompiledValue &compiled)
{
	const std::string value = trimCssValue(rawValue);
	const std::string lower = toLowerAscii(value);
	if (lower.empty() || lower == "none") {
		compiled.lengths[0].unit = CssLengthUnit::Raw;
		compiled.lengths[0].value = 0.0f;
		return true;
	}
	if (lower.find("linear-gradient") == std::string::npos ||
	    lower.find("to right") == std::string::npos ||
	    lower.find("transparent") == std::string::npos) {
		return false;
	}

	const std::size_t calcStart = lower.find("calc(");
	if (calcStart == std::string::npos) return false;
	const std::size_t innerStart = calcStart + 5;
	int depth = 1;
	std::size_t end = innerStart;
	for (; end < value.size(); ++end) {
		if (value[end] == '(') depth++;
		else if (value[end] == ')') {
			if (--depth == 0) break;
		}
	}
	if (end <= innerStart || end >= value.size()) return false;

	const std::string inner = trimCssValue(value.substr(innerStart, end - innerStart));
	const std::string innerLower = toLowerAscii(inner);
	if (innerLower.rfind("100%", 0) != 0) return false;
	depth = 0;
	for (std::size_t i = 0; i < inner.size(); ++i) {
		const char c = inner[i];
		if (c == '(') depth++;
		else if (c == ')' && depth > 0) depth--;
		else if (c == '-' && depth == 0)
			return parseCompiledLengthSpec(inner.substr(i + 1), compiled.lengths[0]);
	}
	return false;
}

bool isUnsetFlexBasisToken(const std::string &value)
{
	const std::string lower = toLowerAscii(trimCssValue(value));
	return lower == "auto" ||
	       lower == "content" ||
	       lower == "max-content" ||
	       lower == "min-content" ||
	       lower == "fit-content";
}

bool compileFlexBasisValue(const std::string &value, CssCompiledValue &compiled)
{
	const std::string text = trimCssValue(value);
	if (text.empty()) return false;
	compiled.aux = 0;
	if (isUnsetFlexBasisToken(text)) return true;
	if (!parseCompiledLengthSpec(text, compiled.lengths[0])) return false;
	if (compiled.lengths[0].unit != CssLengthUnit::Expression && compiled.lengths[0].value < 0) return false;
	compiled.aux = 1;
	return true;
}

bool compileFlexShorthandValue(const std::string &value, CssCompiledValue &compiled)
{
	const std::string text = trimCssValue(value);
	if (text.empty()) return false;
	double grow = 0.0;
	double shrink = 1.0;
	int numberIndex = 0;
	CssLengthSpec basis;
	bool hasBasis = false;

	for (const auto &tokenRaw : splitFunctionAwareWords(text)) {
		const std::string token = trimCssValue(tokenRaw);
		const std::string lower = toLowerAscii(token);
		if (token.empty()) continue;
		if (lower == "none") {
			grow = 0.0;
			shrink = 0.0;
			hasBasis = false;
			continue;
		}
		if (isUnsetFlexBasisToken(token)) {
			hasBasis = false;
			continue;
		}
		char *endp = nullptr;
		const double num = std::strtod(token.c_str(), &endp);
		const bool parsedNumber = endp && endp != token.c_str();
		const bool hasUnit = parsedNumber && *endp != '\0';
		if (hasUnit || !parsedNumber) {
			CssLengthSpec candidate;
			if (!parseCompiledLengthSpec(token, candidate)) return false;
			if (candidate.unit != CssLengthUnit::Expression && candidate.value < 0) return false;
			basis = candidate;
			hasBasis = true;
			continue;
		}
		if (parsedNumber) {
			if (numberIndex == 0) grow = num;
			else if (numberIndex == 1) shrink = num;
			numberIndex++;
			continue;
		}
		return false;
	}

	compiled.values[0] = rawNumber(grow);
	compiled.values[1] = rawNumber(shrink);
	compiled.aux = hasBasis ? 1 : 0;
	if (hasBasis) compiled.lengths[0] = basis;
	return true;
}

bool compileFilterBlurValue(const std::string &value, CssCompiledValue &compiled)
{
	const std::string text = trimCssValue(value);
	const std::string lower = toLowerAscii(text);
	if (lower.empty() || lower == "none") {
		compiled.aux = 0;
		return true;
	}
	const std::size_t blur = lower.find("blur(");
	if (blur == std::string::npos) {
		compiled.aux = 0;
		return true;
	}
	std::size_t i = blur + 5;
	int depth = 1;
	const std::size_t argStart = i;
	while (i < text.size() && depth > 0) {
		if (text[i] == '(') depth++;
		else if (text[i] == ')') depth--;
		++i;
	}
	if (depth != 0 || i <= argStart) return false;
	if (!parseCompiledLengthSpec(text.substr(argStart, i - argStart - 1), compiled.lengths[0])) return false;
	compiled.aux = 1;
	return true;
}

bool compileBoxShadowValue(const std::string &value, CssCompiledValue &compiled)
{
	const std::string text = trimCssValue(value);
	const std::string lowerText = toLowerAscii(text);
	compiled.aux = 0;
	compiled.values[0] = 0;
	compiled.values[1] = 0;
	if (text.empty() || lowerText == "none") return true;

	// aux: 1 = inset layer, 2 = outer layer (see parseBoxShadow for the choice).
	for (const auto &rawLayer : splitTopLevel(text, ',')) {
		const auto tokens = splitFunctionAwareWords(rawLayer);
		bool inset = false;
		std::vector<CssLengthSpec> lengths;
		ParsedCssColor color;
		color.r = 0;
		color.g = 0;
		color.b = 0;
		color.a = 255;
		color.valid = true;
		for (const auto &token : tokens) {
			const std::string lower = toLowerAscii(trimCssValue(token));
			if (lower == "inset") {
				inset = true;
				continue;
			}
			if (isBoxShadowColorToken(token)) {
				const ParsedCssColor parsed = parseCssColor(firstColorToken(token));
				if (parsed.valid) color = parsed;
				continue;
			}
			if (lower == "outset") continue;
			CssLengthSpec length;
			if (!parseCompiledLengthSpec(token, length)) return false;
			if (lengths.size() < 4) lengths.push_back(length);
		}
		if (!inset && compiled.aux == 2) continue;
		compiled.aux = inset ? 1 : 2;
		for (std::size_t i = 0; i < 4; ++i) compiled.lengths[i] = i < lengths.size() ? lengths[i] : CssLengthSpec{};
		compiled.values[0] = static_cast<std::int32_t>(cssColorStyleValue(color));
		compiled.values[1] = color.a;
		if (inset) return true;
	}
	return true;
}

bool compileBorderWidthBox(const std::string &value, CssCompiledValue &compiled)
{
	const auto parts = splitFunctionAwareWords(value);
	if (parts.empty() || parts.size() > 4) return false;
	for (std::size_t i = 0; i < parts.size(); ++i) {
		if (isNegativeLengthLiteral(parts[i]) || !parseCompiledLengthSpec(parts[i], compiled.lengths[i])) return false;
	}
	if (parts.size() < 2) compiled.lengths[1] = compiled.lengths[0];
	if (parts.size() < 3) compiled.lengths[2] = compiled.lengths[0];
	if (parts.size() < 4) compiled.lengths[3] = compiled.lengths[1];
	return true;
}

bool compileBorderShorthandValue(const std::string &value, CssCompiledValue &compiled)
{
	const auto parts = splitFunctionAwareWords(value);
	if (parts.empty()) return false;
	compiled.lengths[0] = {3.0f, CssLengthUnit::Px};
	// The shorthand resets border-style; with no style keyword it is none and
	// the border draws nothing, as in CSS.
	compiled.values[2] = kBorderStyleNone;
	bool foundWidth = false;
	bool noStroke = false;
	for (const auto &part : parts) {
		const std::string token = toLowerAscii(part);
		if (token == "currentcolor") continue;
		if (token == "none" || token == "hidden") { noStroke = true; continue; }
		if (token == "groove" || token == "ridge" || token == "inset" || token == "outset") {
			compiled.values[2] = token == "groove" ? 1 : token == "ridge" ? 2 : token == "inset" ? 3 : 4;
			continue;
		}
		if (token == "dashed" || token == "dotted") {
			compiled.values[2] = token == "dashed" ? kBorderStyleDashed : kBorderStyleDotted;
			continue;
		}
		if (token == "solid" || token == "double") { compiled.values[2] = 0; continue; }
		if (parseCssColor(part).valid) continue;
		if (foundWidth || isNegativeLengthLiteral(part)) return false;
		if (token == "thin" || token == "medium" || token == "thick")
			compiled.lengths[0] = {token == "thin" ? 1.0f : token == "medium" ? 3.0f : 5.0f, CssLengthUnit::Px};
		else if (!parseCompiledLengthSpec(part, compiled.lengths[0])) return false;
		foundWidth = true;
	}
	if (noStroke) compiled.lengths[0] = {0.0f, CssLengthUnit::Px};
	compiled.aux = 0;
	for (const auto &part : parts) {
		if (part.empty()) continue;
		if (parseCssColor(part).valid) {
			const ParsedCssColor color = parseCssColor(part);
			if (!color.valid) return false;
			compiled.aux = 1;
			compiled.values[0] = static_cast<std::int32_t>(cssColorStyleValue(color));
			compiled.values[1] = color.a;
			return true;
		}
	}
	return true;
}

int borderSideForDeclaration(CssDeclarationId declaration)
{
	switch (declaration) {
	case CssDeclarationId::BorderTop: return 0;
	case CssDeclarationId::BorderRight: return 1;
	case CssDeclarationId::BorderBottom: return 2;
	case CssDeclarationId::BorderLeft: return 3;
	default: return -1;
	}
}

bool compileBorderRadiusValue(const std::string &value, CssCompiledValue &compiled)
{
	const auto axes = splitTopLevel(value, '/');
	const auto parts = splitWords(axes.empty() ? value : axes[0]);
	if (parts.empty() || parts.size() > 4) return false;
	if (!parseCompiledLengthSpec(parts[0], compiled.lengths[0])) return false;
	compiled.lengths[1] = compiled.lengths[0];
	compiled.lengths[2] = compiled.lengths[0];
	compiled.lengths[3] = compiled.lengths[1];
	if (parts.size() > 1 && !parseCompiledLengthSpec(parts[1], compiled.lengths[1])) return false;
	if (parts.size() > 2 && !parseCompiledLengthSpec(parts[2], compiled.lengths[2])) return false;
	if (parts.size() > 3 && !parseCompiledLengthSpec(parts[3], compiled.lengths[3])) return false;
	if (parts.size() <= 2) compiled.lengths[2] = compiled.lengths[0];
	if (parts.size() <= 3) compiled.lengths[3] = compiled.lengths[1];
	return true;
}

bool compileGridTrackSpec(const std::string &rawToken, CssCompiledGridTrack &track)
{
	const std::string token = trimCssValue(rawToken);
	const std::string lower = toLowerAscii(token);
	if (token.empty()) return false;
	if (lower == "auto") {
		track.type = 0;
		track.value = 0;
		track.length = {};
		return true;
	}
	if (startsWith(lower, "minmax(")) {
		const auto parts = splitTopLevel(functionInner(token, "minmax"), ',');
		if (parts.empty()) return false;
		const std::string preferred = parts.size() > 1 ? parts[1] : parts[0];
		return compileGridTrackSpec(preferred, track);
	}
	if (lower.size() > 2 && lower.substr(lower.size() - 2) == "fr") {
		char *end = nullptr;
		const double fr = std::strtod(lower.c_str(), &end);
		if (end == lower.c_str()) return false;
		while (*end == ' ') ++end;
		if (end[0] != 'f' || end[1] != 'r') return false;
		track.type = 2;
		track.value = static_cast<std::int16_t>(std::max(1, rawNumber(fr)));
		track.length = {};
		return true;
	}
	CssLengthSpec length;
	if (!parseCompiledLengthSpec(token, length)) return false;
	track.type = 1;
	track.value = 0;
	track.length = length;
	return true;
}

bool appendCompiledGridTrackToken(const std::string &token, CssCompiledGridTemplate &grid)
{
	CssCompiledGridTrack track;
	if (!compileGridTrackSpec(token, track)) return false;
	if (grid.count < kMaxGridTracks) grid.tracks[grid.count++] = track;
	return true;
}

std::uint16_t storeCompiledCssGridTemplate(const CssCompiledGridTemplate &grid)
{
	auto &list = compiledCssGridTemplates();
	if (list.size() >= kNoCompiledCssGridTemplate) return kNoCompiledCssGridTemplate;
	list.push_back(grid);
	return static_cast<std::uint16_t>(list.size() - 1);
}

bool parseGridTemplateSpec(const std::string &value, CssCompiledGridTemplate &grid)
{
	if (toLowerAscii(trimCssValue(value)) == "none") return true;
	if (trimCssValue(value).empty()) return false;
	for (const auto &token : splitFunctionAwareWords(value)) {
		const std::string lower = toLowerAscii(trimCssValue(token));
		if (startsWith(lower, "repeat(")) {
			if (lower.back() != ')') return false;
			const auto parts = splitTopLevel(functionInner(token, "repeat"), ',');
			if (parts.size() != 2) return false;
			const auto tracks = splitFunctionAwareWords(parts[1]);
			if (tracks.empty()) return false;
			// An automatic repeat (one per template) of fixed sizes is kept once
			// and repeated by grid layout (CSS Grid 7.2.3.2).
			const std::string countWord = toLowerAscii(trimCssValue(parts[0]));
			if (countWord == "auto-fill" || countWord == "auto-fit") {
				if (grid.autoRepeat || grid.count + tracks.size() > static_cast<std::size_t>(kMaxGridTracks)) return false;
				const int start = grid.count;
				for (const auto &track : tracks) {
					if (!appendCompiledGridTrackToken(track, grid)) return false;
					if (grid.tracks[grid.count - 1].type != 1) return false;
				}
				grid.autoRepeat = static_cast<std::uint8_t>(0x80 | (countWord == "auto-fit" ? 0x40 : 0) | (start << 3) | (grid.count - start - 1));
				continue;
			}
			int count;
			if (!parseOrder(parts[0], count) || count <= 0) return false;
			for (int i = 0; i < std::min(count, kMaxGridTracks); ++i)
				for (const auto &track : tracks)
					if (!appendCompiledGridTrackToken(track, grid)) return false;
		} else if (!appendCompiledGridTrackToken(token, grid)) return false;
	}
	return true;
}

bool splitGridTemplate(const std::string &value, std::string &rows, std::string &columns)
{
	if (toLowerAscii(trimCssValue(value)) == "none") { rows = columns = "none"; return true; }
	const auto parts = splitTopLevel(value, '/');
	if (parts.size() != 2) return false;
	rows = trimCssValue(parts[0]); columns = trimCssValue(parts[1]);
	CssCompiledGridTemplate r, c;
	return parseGridTemplateSpec(rows, r) && parseGridTemplateSpec(columns, c);
}

bool compileGridTemplateValue(const std::string &value, CssCompiledValue &compiled)
{
	CssCompiledGridTemplate grid;
	if (!parseGridTemplateSpec(value, grid)) return false;
	const std::uint16_t handle = storeCompiledCssGridTemplate(grid);
	if (handle == kNoCompiledCssGridTemplate) return false;
	compiled.values[0] = static_cast<std::int32_t>(handle);
	return true;
}

bool sameCompiledLengthSpec(const CssLengthSpec &a, const CssLengthSpec &b)
{
	return a.unit == b.unit && std::fabs(static_cast<double>(a.value) - static_cast<double>(b.value)) < 0.0001;
}

bool compileColorStopLengthSpec(const std::string &stop, CssLengthSpec &out)
{
	const std::string token = gradientColorTokenForStop(stop);
	const std::size_t tokenStart = stop.find(token);
	const std::string rest = tokenStart == std::string::npos
	    ? std::string()
	    : trimCssValue(stop.substr(tokenStart + token.size()));
	if (rest.empty()) return false;
	const auto parts = splitWords(rest);
	if (parts.empty()) return false;
	return parseCompiledLengthSpec(parts[0], out);
}

bool compiledGridLineLengthIsSafe(const CssLengthSpec &length)
{
	if (!std::isfinite(static_cast<double>(length.value)) || length.value < 1.0f) return false;
	return length.unit == CssLengthUnit::Raw || length.unit == CssLengthUnit::Px;
}

CssCompiledLinearGradient compileLinearGradientLayer(const ParsedLinearGradient &gradient)
{
	CssCompiledLinearGradient out;
	out.fromStyleColor = static_cast<std::int32_t>(cssColorStyleValue(gradient.from));
	out.fromNativeColor = cssColorNative(gradient.from);
	out.midNativeColor = gradient.hasMid ? cssColorNative(gradient.mid) : 0;
	out.toNativeColor = cssColorNative(gradient.to);
	out.fromAlpha = static_cast<std::uint8_t>(gradient.from.a);
	out.midAlpha = static_cast<std::uint8_t>(gradient.hasMid ? gradient.mid.a : 255);
	out.toAlpha = static_cast<std::uint8_t>(gradient.to.a);
	out.midStopPermille = static_cast<std::uint16_t>(gradient.midStopPermille);
	out.toStopPermille = static_cast<std::uint16_t>(gradient.toStopPermille);
	out.hasMid = gradient.hasMid ? 1 : 0;
	out.angleTenths = static_cast<std::int16_t>(gradient.angleTenths);
	out.space = gradient.space;
	return out;
}

bool compileLinearGradientLayerValue(const std::string &value, CssCompiledLinearGradient &out)
{
	const std::string call = lastFunctionCall(value, "linear-gradient");
	if (call.empty()) return false;
	const std::string inner = functionInner(call, "linear-gradient");
	const auto parts = splitTopLevel(inner, ',');
	if (parts.size() < 2) return false;

	std::size_t colorStart = 0;
	int angleTenths = 1800;
	int space = 0;
	switch (linearGradientPrelude(parts[0], angleTenths, space)) {
	case -1: return false;
	case 1: colorStart = 1; break;
	default: break;
	}
	// A variable in the angle or interpolation space is substituted when the
	// rule applies (parseLinearGradient), not compiled here.
	if (colorStart == 1 && parts[0].find("var(") != std::string::npos) return false;
	out.space = static_cast<std::uint8_t>(space);
	if (colorStart >= parts.size()) return false;

	CompiledCssColorRef from;
	if (!compileGradientColorStopRef(parts[colorStart], from)) return false;
	setCompiledLinearGradientFrom(out, from);

	if (parts.size() == colorStart + 2) {
		const int fromStop = colorStopPermille(parts[colorStart], -1);
		if (fromStop > 0 && fromStop < 1000) {
			setCompiledLinearGradientMid(out, from);
			out.midStopPermille = static_cast<std::uint16_t>(fromStop);
			out.hasMid = 1;
		}
	} else if (parts.size() > colorStart + 2) {
		CompiledCssColorRef mid;
		if (!compileGradientColorStopRef(parts[colorStart + 1], mid)) return false;
		setCompiledLinearGradientMid(out, mid);
		out.midStopPermille = static_cast<std::uint16_t>(colorStopPermille(parts[colorStart + 1], 500));
		out.hasMid = 1;
	}

	CompiledCssColorRef to;
	if (!compileGradientColorStopRef(parts.back(), to)) return false;
	setCompiledLinearGradientTo(out, to);
	int toStopPermille = colorStopPermilleUnclamped(parts.back(), 1000);
	if (toStopPermille <= 0) toStopPermille = 1;
	if (out.hasMid && toStopPermille <= out.midStopPermille) toStopPermille = out.midStopPermille + 1;
	out.toStopPermille = static_cast<std::uint16_t>(toStopPermille);
	out.angleTenths = static_cast<std::int16_t>(angleTenths);
	return true;
}

CssCompiledRadialGradient compileRadialGradientLayer(const ParsedRadialGradient &gradient)
{
	CssCompiledRadialGradient out;
	out.fromNativeColor = cssColorNative(gradient.from);
	out.toNativeColor = cssColorNative(gradient.to);
	out.fromAlpha = static_cast<std::uint8_t>(gradient.from.a);
	out.toAlpha = static_cast<std::uint8_t>(gradient.to.a);
	out.stopPermille = static_cast<std::uint16_t>(gradient.stopPermille);
	out.fromStop = static_cast<std::uint16_t>(gradient.fromStop);
	out.units = static_cast<std::uint8_t>(gradient.units);
	out.cxPermille = static_cast<std::int16_t>(gradient.cxPermille);
	out.cyPermille = static_cast<std::int16_t>(gradient.cyPermille);
	out.rxPermille = static_cast<std::int16_t>(gradient.rxPermille);
	out.ryPermille = static_cast<std::int16_t>(gradient.ryPermille);
	return out;
}

bool compileGradientLineLayer(const std::string &value, CssCompiledBackground &background, bool &matchedLineLayer)
{
	matchedLineLayer = false;
	const std::string call = lastFunctionCall(value, "linear-gradient");
	if (call.empty()) return false;
	const std::string inner = functionInner(call, "linear-gradient");
	const auto parts = splitTopLevel(inner, ',');
	if (parts.size() < 2) return false;

	std::size_t colorStart = 0;
	int angleTenths = 1800;
	const std::string first = trimCssValue(parts[0]);
	if (first.find("deg") != std::string::npos || first.find("turn") != std::string::npos || first.find("rad") != std::string::npos) {
		angleTenths = numericRotateTenths(parseAngleDegrees(first));
		colorStart = 1;
	} else if (first.rfind("to ", 0) == 0) {
		const std::string direction = toLowerAscii(first);
		if (direction.find("right") != std::string::npos) angleTenths = 900;
		else if (direction.find("left") != std::string::npos) angleTenths = 2700;
		else if (direction.find("top") != std::string::npos) angleTenths = 0;
		else angleTenths = 1800;
		colorStart = 1;
	}
	if (colorStart + 1 >= parts.size()) return false;

	const ParsedCssColor firstColor = parseGradientColorStop(parts[colorStart]);
	const ParsedCssColor secondColor = parseGradientColorStop(parts[colorStart + 1]);
	CssLengthSpec firstLength;
	const bool hasFirstLength = compileColorStopLengthSpec(parts[colorStart], firstLength);
	if (hasFirstLength && secondColor.valid && secondColor.a == 0) matchedLineLayer = true;
	if (!firstColor.valid || !secondColor.valid || firstColor.a == 0 || secondColor.a != 0 ||
	    !hasFirstLength)
		return false;

	matchedLineLayer = true;
	if (!compiledGridLineLengthIsSafe(firstLength)) return false;
	CssLengthSpec secondLength;
	if (compileColorStopLengthSpec(parts[colorStart + 1], secondLength)) {
		if (!compiledGridLineLengthIsSafe(secondLength)) return false;
		if (!sameCompiledLengthSpec(firstLength, secondLength)) return false;
	}

	const bool vertical = gradientLineIsVertical(angleTenths);
	background.gridAxes |= vertical ? 1 : 2;
	background.gridColor = cssColorNative(firstColor);
	background.gridAlpha = static_cast<std::uint8_t>(firstColor.a);
	if (vertical) {
		background.gridLineX = firstLength;
		background.hasGridLineX = 1;
	} else {
		background.gridLineY = firstLength;
		background.hasGridLineY = 1;
	}
	return true;
}

std::uint16_t storeCompiledCssBackground(const CssCompiledBackground &background)
{
	auto &list = compiledCssBackgrounds();
	if (list.size() >= kNoCompiledCssBackground) return kNoCompiledCssBackground;
	list.push_back(background);
	return static_cast<std::uint16_t>(list.size() - 1);
}

int storeBackgroundClipList(const std::vector<std::uint8_t> &clips)
{
	if (clips.empty()) return -1;
	if (std::all_of(clips.begin(), clips.end(), [](auto clip) { return clip == 0; })) return 0;
	auto &lists = backgroundClipLists();
	for (std::size_t i = 0; i < lists.size(); ++i) if (lists[i] == clips) return static_cast<int>(i + 1);
	if (lists.size() >= 65535) return -1;
	lists.push_back(clips);
	return static_cast<int>(lists.size());
}

int backgroundBoxValue(const std::string &word)
{
	return word == "border-box" ? 0 : word == "padding-box" ? 1 : word == "content-box" ? 2 : -1;
}

int compileBackgroundClip(const std::string &value, bool shorthand = false)
{
	const auto lower = toLowerAscii(trimCssValue(value));
	if (lower == "initial" || lower == "unset") return 0;
	std::vector<std::uint8_t> clips;
	for (const auto &layer : splitTopLevel(lower, ',')) {
		if (!shorthand) {
			const auto word = trimCssValue(layer);
			int clip = word == "text" ? 3 : word == "border-area" ? 4 : backgroundBoxValue(word);
			// border-area || text (CSS Backgrounds 4): the union of both areas, 5.
			if (clip < 0) {
				const auto words = splitWords(word);
				if (words.size() == 2 && words[0] != words[1] && (words[0] == "text" || words[0] == "border-area") &&
				    (words[1] == "text" || words[1] == "border-area")) clip = 5;
			}
			if (clip < 0) return -1;
			clips.push_back(clip);
		} else {
			int clip = 0, boxes = 0;
			bool text = false;
			for (const auto &word : splitWords(layer)) {
				if (word == "text") { if (text) return -1; text = true; continue; }
				const int box = backgroundBoxValue(word);
				if (box >= 0) { clip = box; if (++boxes > 2) return -1; }
			}
			if (text) { if (boxes > 1) return -1; clip = 3; }
			clips.push_back(clip);
		}
	}
	return storeBackgroundClipList(clips);
}

#if GEA_CSS_BACKGROUND_BLEND
// background-blend-mode as an interned per-layer list; the handle is one
// byte, so an app gets 255 distinct non-normal lists.
int compileBackgroundBlendMode(const std::string &value)
{
	static constexpr const char *kModes[] = {"normal", "multiply", "screen", "overlay", "darken", "lighten",
	    "color-dodge", "color-burn", "hard-light", "soft-light", "difference", "exclusion", "hue", "saturation",
	    "color", "luminosity"};
	const auto lower = toLowerAscii(trimCssValue(value));
	if (lower == "initial" || lower == "unset") return 0;
	std::vector<std::uint8_t> modes;
	for (const auto &layer : splitTopLevel(lower, ',')) {
		const auto word = trimCssValue(layer);
		const auto *mode = std::find_if(std::begin(kModes), std::end(kModes), [&](const char *name) { return word == name; });
		if (mode == std::end(kModes)) return -1;
		modes.push_back(static_cast<std::uint8_t>(mode - std::begin(kModes)));
	}
	if (modes.empty()) return -1;
	if (std::all_of(modes.begin(), modes.end(), [](auto mode) { return mode == 0; })) return 0;
	auto &lists = backgroundBlendLists();
	for (std::size_t i = 0; i < lists.size(); ++i) if (lists[i] == modes) return static_cast<int>(i + 1);
	if (lists.size() >= 255) return -1;
	lists.push_back(modes);
	return static_cast<int>(lists.size());
}
#endif

ParsedCssColor backgroundBaseColor(const std::string &value)
{
	ParsedCssColor color;
	for (const auto &layer : splitTopLevel(value, ','))
		for (const auto &word : splitWords(layer)) {
			const ParsedCssColor candidate = parseCssColor(word);
			if (candidate.valid) color = candidate;
		}
	return color;
}

const CssCompiledBackground *compiledCssBackgroundForHandle(std::uint16_t handle);
bool backgroundImageIsValid(int handle, int nodeId);

// line-clamp (CSS Overflow 4) and its longhands as MaxLines, LineClampContinue,
// LineClampDiscard, BlockEllipsis and BlockEllipsisString writes. A custom ellipsis string is
// interned as a CSS atom; an empty one paints nothing, like none.
// Returns the write count, 0 for an invalid value, -1 for other declarations.
int lineClampWrites(CssDeclarationId declaration, const std::string &value, StaticStylePropertyValue out[5])
{
	const bool shorthand = declaration == CssDeclarationId::LineClamp || declaration == CssDeclarationId::WebkitLineClamp;
	if (!shorthand && declaration != CssDeclarationId::MaxLines && declaration != CssDeclarationId::Continue &&
	    declaration != CssDeclarationId::BlockEllipsis) return -1;
	const std::string trimmed = trimCssValue(value);
	std::string lower = toLowerAscii(trimmed);
	bool quoted = false;
	std::string custom;
	const auto quote = lower.find_first_of("\"'");
	if (quote != std::string::npos) {
		const auto close = lower.find(lower[quote], quote + 1);
		if (close == std::string::npos) return 0;
		custom = trimmed.substr(quote + 1, close - quote - 1);
		lower.erase(quote, close - quote + 1);
		quoted = true;
	}
	const int customAtom = custom.empty() ? 0 : internCssAtom(custom);
	auto lineCount = [](const std::string &word, int &n) {
		if (word.empty() || word.size() > 6 || word.find_first_not_of("0123456789") != std::string::npos) return false;
		n = std::min(255, std::atoi(word.c_str()));
		return n >= 1;
	};
	const auto words = splitWords(lower);
	if (declaration == CssDeclarationId::MaxLines) {
		int lines = 0;
		if (quoted || words.size() != 1 || (words[0] != "none" && !lineCount(words[0], lines))) return 0;
		out[0] = {Property::MaxLines, lines};
		return 1;
	}
	if (declaration == CssDeclarationId::Continue) {
		if (quoted || words.size() != 1 || (words[0] != "auto" && words[0] != "collapse" && words[0] != "discard")) return 0;
		out[0] = {Property::LineClampContinue, words[0] != "auto"};
		out[1] = {Property::LineClampDiscard, words[0] == "discard"};
		return 2;
	}
	if (declaration == CssDeclarationId::BlockEllipsis) {
		const bool keyword = !quoted && words.size() == 1 && (words[0] == "none" || words[0] == "auto");
		if (!keyword && !(quoted && words.empty())) return 0;
		out[0] = {Property::BlockEllipsis, quoted ? customAtom != 0 : words[0] == "auto"};
		out[1] = {Property::BlockEllipsisString, customAtom};
		return 2;
	}
	int lines = 0;
	bool automatic = false, ellipsis = true;
	if (!quoted && words.size() == 1 && words[0] == "none") {
		out[0] = {Property::MaxLines, 0};
		out[1] = {Property::LineClampContinue, 0};
		out[2] = {Property::BlockEllipsis, 0};
		out[3] = {Property::BlockEllipsisString, 0};
		// Also clears LineClampDiscard (setStyleValue).
		out[4] = {Property::LineClampAuto, 0};
		return 5;
	}
	for (const auto &word : words) {
		if (lineCount(word, lines)) continue;
		if (word == "auto" && declaration == CssDeclarationId::LineClamp) automatic = true;
		else if (word == "no-ellipsis" && declaration == CssDeclarationId::LineClamp) ellipsis = false;
		else if (word != "-webkit-legacy") return 0;
	}
	// A line count, auto, or both: then the block size clamps too, wherever
	// it comes first. A block ellipsis alone means auto too (css-overflow-4).
	if (lines == 0 && !automatic && declaration == CssDeclarationId::LineClamp && (quoted || !ellipsis)) automatic = true;
	if ((lines == 0 && !automatic) || (!ellipsis && quoted)) return 0;
	// -webkit-line-clamp is the legacy form, which clamps only display:
	// -webkit-box. Gea has no such display, so it never collapses here.
	out[0] = {Property::MaxLines, lines};
	out[1] = {Property::LineClampContinue, declaration == CssDeclarationId::LineClamp};
	out[2] = {Property::BlockEllipsis, ellipsis && (!quoted || customAtom != 0)};
	out[3] = {Property::BlockEllipsisString, customAtom};
	// Also clears LineClampDiscard (setStyleValue).
	out[4] = {Property::LineClampAuto, lines > 0 && automatic};
	return 5;
}

#if GEA_CSS_BORDER_IMAGE
BorderImageSides initialBorderImageSides(int which)
{
	BorderImageSides sides;
	for (int i = 0; i < 4; ++i) {
		sides.kind[i] = which == 0 ? 2 : 0;
		sides.value[i] = which == 0 ? 100.0f : which == 1 ? 1.0f : 0.0f;
	}
	return sides;
}

bool sameBorderImageSides(const BorderImageSides &a, const BorderImageSides &b)
{
	return a.fill == b.fill && std::equal(a.kind, a.kind + 4, b.kind) && std::equal(a.value, a.value + 4, b.value);
}

// One-byte handle for a slice (0), width (1) or outset (2) list; 0 is initial.
int internBorderImageSides(int which, const BorderImageSides &sides)
{
	if (sameBorderImageSides(sides, initialBorderImageSides(which))) return 0;
	auto &list = borderImageSideLists();
	for (std::size_t i = 0; i < list.size(); ++i) if (sameBorderImageSides(list[i], sides)) return static_cast<int>(i + 1);
	if (list.size() >= 255) return -1;
	list.push_back(sides);
	return static_cast<int>(list.size());
}

// Tokens of a border-image value: function-aware words, with '/' on its own.
std::vector<std::string> borderImageTokens(const std::string &value)
{
	std::vector<std::string> tokens;
	std::string current;
	int depth = 0;
	for (const char c : value) {
		if (c == '(') ++depth;
		else if (c == ')' && depth > 0) --depth;
		if (depth == 0 && (c == '/' || std::isspace(static_cast<unsigned char>(c)))) {
			if (!current.empty()) tokens.push_back(current);
			current.clear();
			if (c == '/') tokens.emplace_back("/");
			continue;
		}
		current += c;
	}
	if (!current.empty()) tokens.push_back(current);
	return tokens;
}

// A border-image-source handle: 0 for none and for images Gea cannot paint
// (only linear-gradient() paints), -1 when invalid.
int borderImageSourceHandle(const std::string &token)
{
	const auto lower = toLowerAscii(trimCssValue(token));
	if (lower == "none") return 0;
	if (lower.rfind("linear-gradient(", 0) != 0) return lower.find('(') != std::string::npos ? 0 : -1;
	const ParsedLinearGradient parsed = parseLinearGradient(token);
	if (!parsed.valid) return -1;
	const CssCompiledLinearGradient g = compileLinearGradientLayer(parsed);
	const BorderImageSource source{g.fromNativeColor, g.midNativeColor, g.toNativeColor, g.fromAlpha, g.midAlpha, g.toAlpha,
	                               g.hasMid, g.midStopPermille, g.toStopPermille, g.angleTenths};
	auto same = [&](const BorderImageSource &a) {
		return a.from == source.from && a.mid == source.mid && a.to == source.to && a.fromAlpha == source.fromAlpha &&
		       a.midAlpha == source.midAlpha && a.toAlpha == source.toAlpha && a.hasMid == source.hasMid &&
		       a.midStop == source.midStop && a.toStop == source.toStop && a.angle == source.angle;
	};
	auto &list = borderImageSources();
	for (std::size_t i = 0; i < list.size(); ++i)
		if (same(list[i])) return static_cast<int>(i + 1);
	if (list.size() >= 255) return -1;
	list.push_back(source);
	return static_cast<int>(list.size());
}

// Kind of one slice (0), width (1) or outset (2) value, -1 when invalid.
// Font-relative lengths are not resolved here and are rejected.
int borderImageSideValue(const std::string &token, int which, float *value)
{
	const auto word = toLowerAscii(token);
	if (which == 1 && word == "auto") { *value = 0.0f; return 3; }
	CssLengthSpec length;
	if (!parseCompiledLengthSpec(word, length) || length.value < 0.0f) return -1;
	*value = length.value;
	if (length.unit == CssLengthUnit::Raw) return 0;
	if (length.unit == CssLengthUnit::Percent && which != 2) return 2;
	if (length.unit != CssLengthUnit::Px || which == 0) return -1;
	*value = static_cast<float>(cssPixelLength(length.value));
	return 1;
}

bool borderImageSideToken(const std::string &token, int which)
{
	float value = 0.0f;
	return (which == 0 && toLowerAscii(token) == "fill") || borderImageSideValue(token, which, &value) >= 0;
}

// One to four values in [begin, end) as box sides, plus fill for a slice.
bool parseBorderImageSides(const std::vector<std::string> &tokens, std::size_t begin, std::size_t end, int which, BorderImageSides &out)
{
	int count = 0;
	for (std::size_t i = begin; i < end; ++i) {
		if (which == 0 && toLowerAscii(tokens[i]) == "fill") {
			if (out.fill) return false;
			out.fill = 1;
			continue;
		}
		if (count == 4) return false;
		const int kind = borderImageSideValue(tokens[i], which, &out.value[count]);
		if (kind < 0) return false;
		out.kind[count++] = static_cast<std::uint8_t>(kind);
	}
	if (!count) return false;
	for (int i = count; i < 4; ++i) {
		const int from = count == 1 ? 0 : i - 2;
		out.kind[i] = out.kind[from];
		out.value[i] = out.value[from];
	}
	return true;
}

int borderImageRepeatKeyword(const std::string &token)
{
	const auto word = toLowerAscii(token);
	return word == "stretch" ? 0 : word == "repeat" ? 1 : word == "round" ? 2 : word == "space" ? 3 : -1;
}

int borderImageRepeatValue(const std::vector<std::string> &tokens, std::size_t begin, std::size_t end)
{
	if (end <= begin || end - begin > 2) return -1;
	const int horizontal = borderImageRepeatKeyword(tokens[begin]);
	const int vertical = end - begin == 2 ? borderImageRepeatKeyword(tokens[begin + 1]) : horizontal;
	return horizontal < 0 || vertical < 0 ? -1 : horizontal | vertical << 2;
}

// border-image (CSS Backgrounds 3, section 6) and its longhands as writes to
// the RareStyle handles. The shorthand resets all five longhands.
int borderImageWrites(CssDeclarationId declaration, const std::string &value, StaticStylePropertyValue out[5])
{
	using D = CssDeclarationId;
	static constexpr Property kSideProperties[] = {Property::BorderImageSlice, Property::BorderImageWidth, Property::BorderImageOutset};
	const int side = declaration == D::BorderImageSliceDeclaration ? 0 : declaration == D::BorderImageWidthDeclaration ? 1 :
	    declaration == D::BorderImageOutsetDeclaration ? 2 : -1;
	if (side < 0 && declaration != D::BorderImage && declaration != D::BorderImageSourceDeclaration &&
	    declaration != D::BorderImageRepeatDeclaration) return -1;
	const auto tokens = borderImageTokens(trimCssValue(value));
	if (tokens.empty()) return 0;
	const auto keyword = toLowerAscii(trimCssValue(value));
	const bool initial = keyword == "initial" || keyword == "unset";
	if (declaration == D::BorderImageSourceDeclaration) {
		const int source = initial ? 0 : tokens.size() == 1 ? borderImageSourceHandle(tokens[0]) : -1;
		if (source < 0) return 0;
		out[0] = {Property::BorderImageSource, source};
		return 1;
	}
	if (declaration == D::BorderImageRepeatDeclaration) {
		const int repeat = initial ? 0 : borderImageRepeatValue(tokens, 0, tokens.size());
		if (repeat < 0) return 0;
		out[0] = {Property::BorderImageRepeat, repeat};
		return 1;
	}
	if (side >= 0) {
		BorderImageSides sides;
		if (!initial && !parseBorderImageSides(tokens, 0, tokens.size(), side, sides)) return 0;
		const int handle = internBorderImageSides(side, initial ? initialBorderImageSides(side) : sides);
		if (handle < 0) return 0;
		out[0] = {kSideProperties[side], handle};
		return 1;
	}
	// <source> || <slice> [ / <width> | / <width>? / <outset> ]? || <repeat>
	int source = -1, repeat = -1;
	bool present[3] = {};
	BorderImageSides sides[3];
	for (std::size_t i = 0; !initial && i < tokens.size();) {
		const auto word = toLowerAscii(tokens[i]);
		if (source < 0 && (word == "none" || word.find('(') != std::string::npos)) {
			source = borderImageSourceHandle(tokens[i++]);
			if (source < 0) return 0;
			continue;
		}
		if (repeat < 0 && borderImageRepeatKeyword(word) >= 0) {
			std::size_t end = i + 1;
			if (end < tokens.size() && borderImageRepeatKeyword(tokens[end]) >= 0) ++end;
			repeat = borderImageRepeatValue(tokens, i, end);
			i = end;
			continue;
		}
		if (present[0]) return 0;
		std::size_t end = i;
		while (end < tokens.size() && borderImageSideToken(tokens[end], 0)) ++end;
		if (!parseBorderImageSides(tokens, i, end, 0, sides[0])) return 0;
		present[0] = true;
		i = end;
		for (int part = 1; part <= 2 && i < tokens.size() && tokens[i] == "/"; ++part) {
			end = ++i;
			while (end < tokens.size() && borderImageSideToken(tokens[end], part)) ++end;
			if (end > i) {
				if (!parseBorderImageSides(tokens, i, end, part, sides[part])) return 0;
				present[part] = true;
			} else if (part == 2 || i >= tokens.size() || tokens[i] != "/") {
				return 0;
			}
			i = end;
		}
	}
	out[0] = {Property::BorderImageSource, std::max(0, source)};
	for (int part = 0; part < 3; ++part) {
		const int handle = internBorderImageSides(part, present[part] ? sides[part] : initialBorderImageSides(part));
		if (handle < 0) return 0;
		out[1 + part] = {kSideProperties[part], handle};
	}
	out[4] = {Property::BorderImageRepeat, std::max(0, repeat)};
	return 5;
}
#endif

#if GEA_CSS_TEXT_EMPHASIS
// text-emphasis (CSS Text Decoration 3.3) and its longhands as writes to the
// ComputedStyle::text_emphasis bits and colour. A string mark is unsupported.
int textEmphasisWrites(CssDeclarationId declaration, const std::string &value, StaticStylePropertyValue out[4])
{
	const bool shorthand = declaration == CssDeclarationId::TextEmphasis;
	if (!shorthand && declaration != CssDeclarationId::TextEmphasisStyleDeclaration &&
	    declaration != CssDeclarationId::TextEmphasisColorDeclaration && declaration != CssDeclarationId::TextEmphasisPositionDeclaration) return -1;
	const auto words = splitFunctionAwareWords(trimCssValue(value));
	if (words.empty()) return 0;
	if (declaration == CssDeclarationId::TextEmphasisPositionDeclaration) {
		int under = -1;
		for (const auto &word : words) {
			const auto lower = toLowerAscii(word);
			if (lower == "over") under = 0;
			else if (lower == "under") under = 0x10;
			else if (lower != "right" && lower != "left") return 0;
		}
		if (under < 0) return 0;
		out[0] = {Property::TextEmphasisPosition, under};
		return 1;
	}
	int mark = -1, open = -1, colorMode = -1, color = 0;
	for (const auto &word : words) {
		const auto lower = toLowerAscii(word);
		if (declaration != CssDeclarationId::TextEmphasisColorDeclaration) {
			if (lower == "none") { mark = 0; continue; }
			if (lower == "filled" || lower == "open") { open = lower == "open" ? 8 : 0; continue; }
			if (lower == "dot" || lower == "circle" || lower == "double-circle" || lower == "triangle" || lower == "sesame") {
				mark = lower == "dot" ? 1 : lower == "circle" ? 2 : lower == "double-circle" ? 3 : lower == "triangle" ? 4 : 5;
				continue;
			}
		}
		if (declaration == CssDeclarationId::TextEmphasisStyleDeclaration || colorMode >= 0) return 0;
		if (lower == "currentcolor") { colorMode = 0; continue; }
		const ParsedCssColor parsed = parseCssColor(word);
		if (!parsed.valid) return 0;
		colorMode = parsed.a == 0 ? 0x40 : 0x20;
		color = static_cast<int>(cssColorStyleValue(parsed));
	}
	int count = 0;
	if (declaration != CssDeclarationId::TextEmphasisColorDeclaration) {
		if (mark < 0 && open < 0) return 0;
		// filled / open alone mean a dot in horizontal text; a shape alone is filled.
		out[count++] = {Property::TextEmphasisStyle, mark == 0 ? 0 : (mark < 0 ? 1 : mark) | (open < 0 ? 0 : open)};
	}
	if (declaration != CssDeclarationId::TextEmphasisStyleDeclaration) {
		if (colorMode < 0) colorMode = 0;
		out[count++] = {Property::TextEmphasisColorMode, colorMode};
		if (colorMode == 0x20) out[count++] = {Property::TextEmphasisColor, color};
	}
	return count;
}
#endif

#if GEA_CSS_TEXT_FILL_COLOR
// -webkit-text-fill-color as TextFillMode, TextFillColor and TextFillAlpha
// writes; currentcolor follows `color` again.
int textFillWrites(CssDeclarationId declaration, const std::string &value, StaticStylePropertyValue out[4])
{
	if (declaration != CssDeclarationId::WebkitTextFillColor) return -1;
	const std::string trimmed = trimCssValue(value);
	if (toLowerAscii(trimmed) == "currentcolor") {
		out[0] = {Property::TextFillMode, 0};
		return 1;
	}
	const ParsedCssColor parsed = parseCssColor(trimmed);
	if (!parsed.valid) return 0;
	out[0] = {Property::TextFillMode, 1};
	out[1] = {Property::TextFillColor, static_cast<int>(cssColorStyleValue(parsed))};
	out[2] = {Property::TextFillAlpha, parsed.a};
	return 3;
}
#endif

// Only whether columns are set matters: line-clamp skips multicol containers.
// columns / column-count / column-width / column-fill as ColumnCount(Set) and
// ColumnWidth(Set) writes plus the column-fill flag. A column width other than
// px is not resolved here and leaves the width auto.
int multicolWrites(CssDeclarationId declaration, const std::string &value, StaticStylePropertyValue out[4])
{
	const auto words = splitWords(toLowerAscii(trimCssValue(value)));
	if (declaration == CssDeclarationId::BreakBefore || declaration == CssDeclarationId::BreakAfter) {
		static const char *const kKeywords[] = {"auto", "avoid", "always", "all", "avoid-page", "page", "left", "right",
		                                        "recto", "verso", "avoid-column", "column", "avoid-region", "region"};
		if (words.size() != 1 || std::find_if(std::begin(kKeywords), std::end(kKeywords), [&](const char *k) { return words[0] == k; }) == std::end(kKeywords))
			return 0;
		// Only column breaks fragment here: column, and always (the innermost
		// fragmentation context, the columns).
		out[0] = {declaration == CssDeclarationId::BreakBefore ? Property::BreakBeforeColumn : Property::BreakAfterColumn,
		          words[0] == "column" || words[0] == "always"};
		return 1;
	}
	if (declaration == CssDeclarationId::ColumnSpan) {
		if (words.size() != 1 || (words[0] != "none" && words[0] != "all")) return 0;
		out[0] = {Property::ColumnSpanAll, words[0] == "all"};
		return 1;
	}
	if (declaration == CssDeclarationId::ColumnFill) {
		if (words.size() != 1 || (words[0] != "auto" && words[0] != "balance" && words[0] != "balance-all")) return 0;
		out[0] = {Property::ColumnFillAuto, words[0] == "auto"};
		return 1;
	}
	const bool shorthand = declaration == CssDeclarationId::Columns;
	if (!shorthand && declaration != CssDeclarationId::ColumnCount && declaration != CssDeclarationId::ColumnWidth) return -1;
	if (words.empty() || words.size() > (shorthand ? 2u : 1u)) return 0;
	bool count = false, width = false;
	int countValue = 0, widthValue = -1;
	for (const auto &word : words) {
		if (word == "auto") continue;
		if (word.find_first_not_of("0123456789") == std::string::npos && word != "0" && declaration != CssDeclarationId::ColumnWidth) {
			count = true;
			countValue = std::min(255, std::atoi(word.c_str()));
		} else if (CssLengthSpec length; declaration != CssDeclarationId::ColumnCount && parseCompiledLengthSpec(word, length)) {
			width = true;
			if (length.unit == CssLengthUnit::Px || length.unit == CssLengthUnit::Raw)
				widthValue = std::max(1, std::min(32767, length.unit == CssLengthUnit::Px ? cssPixelLength(length.value) : rawNumber(length.value)));
		} else return 0;
	}
	int n = 0;
	if (declaration != CssDeclarationId::ColumnWidth) {
		out[n++] = {Property::ColumnCountSet, count};
		out[n++] = {Property::ColumnCount, countValue};
	}
	if (declaration != CssDeclarationId::ColumnCount) {
		out[n++] = {Property::ColumnWidthSet, width};
		out[n++] = {Property::ColumnWidth, widthValue};
	}
	return n;
}

int marginTrimValue(const std::string &raw)
{
	const auto value = toLowerAscii(trimCssValue(raw));
	if (value == "none" || value == "initial" || value == "unset") return 0;
	int flags = 0, grammar = 0;
	for (const auto &word : splitWords(value)) {
		const int bits = word == "block" ? 3 : word == "inline" ? 12 :
		    word == "block-start" ? 1 : word == "block-end" ? 2 :
		    word == "inline-start" ? 4 : word == "inline-end" ? 8 : 0;
		const int group = word == "block" || word == "inline" ? 1 : 2;
		if (!bits || (flags & bits) || (grammar && grammar != group)) return -1;
		flags |= bits; grammar = group;
	}
	return flags ? flags : -1;
}

Property backgroundPlacementProperty(CssDeclarationId declaration)
{
	switch (declaration) {
	case CssDeclarationId::BackgroundSize: return Property::BackgroundSizeList;
	case CssDeclarationId::BackgroundPosition: return Property::BackgroundPositionList;
	case CssDeclarationId::BackgroundRepeat: return Property::BackgroundRepeatList;
	case CssDeclarationId::BackgroundAttachment: return Property::BackgroundAttachmentList;
	case CssDeclarationId::BackgroundOrigin: return Property::BackgroundOriginList;
	default: return Property::Count;
	}
}

int backgroundPlacementHandle(const ComputedStyle &style, Property property)
{
	const auto &r = rstyle(style);
	switch (property) {
	case Property::BackgroundSizeList: return r.bg_size_list;
	case Property::BackgroundPositionList: return r.bg_position_list;
	case Property::BackgroundRepeatList: return r.bg_repeat_list;
	case Property::BackgroundAttachmentList: return r.bg_attachment_list;
	case Property::BackgroundOriginList: return r.bg_origin_list;
	default: return -1;
	}
}

int compileBackgroundPlacement(CssDeclarationId declaration, const std::string &raw)
{
	const auto value = toLowerAscii(trimCssValue(raw));
	if (value == "initial" || value == "unset") return -1;
	std::vector<CssBackgroundPair> list;
	for (const auto &layer : splitTopLevel(value, ',')) {
		auto parts = splitWords(layer);
		if (parts.empty()) return -2;
		CssBackgroundPair pair;
		auto length = [&](const std::string &word, CssLengthSpec &out, bool allowAuto) {
			// Percent expressions need an explicit image-area basis, not the
			// containing-block basis used by the general expression evaluator.
			if (word.find('(') != std::string::npos && word.find('%') != std::string::npos) return false;
			return parseCompiledLengthSpec(word, out, allowAuto);
		};
		if (declaration == CssDeclarationId::BackgroundSize) {
			// Gradients have no intrinsic ratio: contain (a = 1) and cover (a = 2)
			// size them as auto does; images keep their ratio.
			if (parts.size() == 1 && (parts[0] == "cover" || parts[0] == "contain")) {
				pair.x.unit = pair.y.unit = CssLengthUnit::Auto;
				pair.a = parts[0] == "contain" ? 1 : 2;
			} else {
				if (parts.size() > 2 || !length(parts[0], pair.x, true)) return -2;
				if (parts.size() == 1) pair.y.unit = CssLengthUnit::Auto;
				else if (!length(parts[1], pair.y, true)) return -2;
				if ((pair.x.unit != CssLengthUnit::Auto && pair.x.value < 0) || (pair.y.unit != CssLengthUnit::Auto && pair.y.value < 0)) return -2;
			}
		} else if (declaration == CssDeclarationId::BackgroundPosition) {
			if (parts.size() > 2) return -2;
			if (parts.size() == 1) {
				if (parts[0] == "top" || parts[0] == "bottom") parts.insert(parts.begin(), "center");
				else parts.push_back("center");
			}
			if (parts[0] == "top" || parts[0] == "bottom" || parts[1] == "left" || parts[1] == "right") std::swap(parts[0], parts[1]);
			for (int axis = 0; axis < 2; ++axis) {
				auto &spec = axis ? pair.y : pair.x;
				const auto &word = parts[axis];
				if (word == "center" || word == (axis ? "top" : "left") || word == (axis ? "bottom" : "right")) {
					spec.unit = CssLengthUnit::Percent;
					spec.value = word == "center" ? 50 : word == (axis ? "top" : "left") ? 0 : 100;
				} else if (!length(word, spec, false)) return -2;
			}
		} else if (declaration == CssDeclarationId::BackgroundRepeat) {
			if (parts.size() == 1 && (parts[0] == "repeat-x" || parts[0] == "repeat-y")) {
				pair.a = parts[0] == "repeat-y"; pair.b = parts[0] == "repeat-x";
			} else {
				if (parts.size() > 2) return -2;
				auto keyword = [](const std::string &s) { return s == "repeat" ? 0 : s == "no-repeat" ? 1 : s == "round" ? 2 : s == "space" ? 3 : -1; };
				pair.a = keyword(parts[0]); pair.b = keyword(parts.size() == 1 ? parts[0] : parts[1]);
				if (pair.a < 0 || pair.b < 0) return -2;
			}
		} else if (declaration == CssDeclarationId::BackgroundAttachment) {
			if (parts.size() != 1) return -2;
			pair.a = parts[0] == "scroll" ? 0 : parts[0] == "fixed" ? 1 : parts[0] == "local" ? 2 : -1;
			if (pair.a < 0) return -2;
		} else if (declaration == CssDeclarationId::BackgroundOrigin) {
			if (parts.size() != 1 || (pair.a = backgroundBoxValue(parts[0])) < 0) return -2;
		} else return -2;
		list.push_back(pair);
	}
	return list.empty() ? -2 : storeBackgroundPlacementList(list);
}

// The placement longhands of a background shorthand's layers (CSS Backgrounds
// 3, 3.10): <bg-position> [ / <bg-size> ]?, <repeat-style>, <attachment>, and
// the first <box> as the origin (the second, and text, set the clip; images,
// gradients and the colour are read elsewhere). Each longhand a layer sets is
// compiled by its own parser, with the initial value for the layers that leave
// it out. False on a word no longhand accepts.
bool compileShorthandPlacement(const std::vector<std::string> &layers, CssCompiledBackground &background)
{
	struct Longhand { CssDeclarationId declaration; const char *initial; std::string joined; bool any = false; };
	Longhand longhands[5] = {{CssDeclarationId::BackgroundSize, "auto"}, {CssDeclarationId::BackgroundPosition, "0% 0%"},
	                         {CssDeclarationId::BackgroundRepeat, "repeat"}, {CssDeclarationId::BackgroundAttachment, "scroll"},
	                         {CssDeclarationId::BackgroundOrigin, "padding-box"}};
	auto numeric = [](const std::string &word) { return std::isdigit(static_cast<unsigned char>(word[0])) || word[0] == '.' || word[0] == '-' || word[0] == '+'; };
	for (std::size_t index = 0; index < layers.size(); ++index) {
		std::string values[5];
		int boxes = 0;
		bool sizing = false;
		std::vector<std::string> tokens;
		for (const auto &word : splitWords(toLowerAscii(layers[index]))) {
			// A size follows its position after a slash that may touch either.
			const std::size_t slash = word.find('(') == std::string::npos ? word.find('/') : std::string::npos;
			if (slash == std::string::npos) { tokens.push_back(word); continue; }
			if (slash > 0) tokens.push_back(word.substr(0, slash));
			tokens.push_back("/");
			if (slash + 1 < word.size()) tokens.push_back(word.substr(slash + 1));
		}
		auto append = [&](int longhand, const std::string &word) {
			if (!values[longhand].empty()) values[longhand] += ' ';
			values[longhand] += word;
		};
		for (const auto &word : tokens) {
			if (word == "/") { sizing = true; continue; }
			if (sizing && (word == "auto" || word == "cover" || word == "contain" || numeric(word))) { append(0, word); continue; }
			sizing = false;
			if (word == "repeat" || word == "no-repeat" || word == "repeat-x" || word == "repeat-y" || word == "round" || word == "space") append(2, word);
			else if (word == "scroll" || word == "fixed" || word == "local") append(3, word);
			else if (backgroundBoxValue(word) >= 0) { if (boxes++ == 0) append(4, word); }
			else if (word == "left" || word == "right" || word == "top" || word == "bottom" || word == "center" || numeric(word)) append(1, word);
			else if (word != "text" && word != "none" && word.find('(') == std::string::npos && word[0] != '#' && !parseCssColor(word).valid) return false;
		}
		for (int i = 0; i < 5; ++i) {
			if (!values[i].empty()) longhands[i].any = true;
			if (index) longhands[i].joined += ',';
			longhands[i].joined += values[i].empty() ? longhands[i].initial : values[i];
		}
	}
	for (int i = 0; i < 5; ++i) {
		if (!longhands[i].any) continue;
		const int handle = compileBackgroundPlacement(longhands[i].declaration, longhands[i].joined);
		if (handle < 0) return false;
		(i == 0 ? background.sizeList : i == 1 ? background.positionList : i == 2 ? background.repeatList :
		 i == 3 ? background.attachmentList : background.originList) = handle;
	}
	return true;
}

void applyBackgroundHandle(NodeHandle node, int handle, bool shorthand, StyleApplicationSource source)
{
	if (!node || !backgroundImageIsValid(handle, node.id())) return;
	if (shorthand) {
		const auto *background = handle >= 0 ? compiledCssBackgroundForHandle(handle) : nullptr;
		setStyleValue(node, Property::BackgroundColor, background ? background->colorStyle : 0, source);
		setStyleValue(node, Property::BackgroundAlpha, background ? background->colorAlpha : 0, source);
		setStyleValue(node, Property::BackgroundClip, background ? background->clip : 0, source);
		setStyleValue(node, Property::BackgroundSizeList, background ? background->sizeList : -1, source);
		setStyleValue(node, Property::BackgroundPositionList, background ? background->positionList : -1, source);
		setStyleValue(node, Property::BackgroundRepeatList, background ? background->repeatList : -1, source);
		setStyleValue(node, Property::BackgroundAttachmentList, background ? background->attachmentList : -1, source);
		setStyleValue(node, Property::BackgroundOriginList, background ? background->originList : -1, source);
	}
	setStyleValue(node, Property::BackgroundImage, handle, source);
	setStyleValue(node, Property::HasBackground, 1, source);
}

#if GEA_CSS_BACKGROUND_IMAGES
// The image a background layer names with url(): -2 without one, -1 when it
// does not load. Each path loads once and stays loaded with the stylesheet.
int backgroundUrlImage(const std::string &layer)
{
	const std::size_t start = toLowerAscii(layer).find("url(");
	if (start == std::string::npos) return -2;
	const std::size_t end = layer.find(')', start + 4);
	if (end == std::string::npos) return -1;
	std::string path = trimCssValue(layer.substr(start + 4, end - start - 4));
	if (path.size() >= 2 && (path.front() == '"' || path.front() == '\'') && path.back() == path.front()) path = path.substr(1, path.size() - 2);
	auto &loaded = backgroundUrlImages();
	for (const auto &[name, image] : loaded) if (name == path) return image;
	bool owned = false;
	const int image = static_cast<int>(gea_host_image_acquire_asset_path(path.c_str(), &owned));
	// An owned image comes with its reference; a host-cached one gets its own.
	if (image >= 0 && !owned) gea::framework::graphics::ImageStore::instance().retain(image);
	loaded.emplace_back(path, image);
	return image;
}
#endif

bool compileBackgroundValue(const std::string &value, CssCompiledValue &compiled)
{
	const std::string lower = toLowerAscii(value);
	if (lower.find("calc(") != std::string::npos ||
	    lower.find("min(") != std::string::npos ||
	    lower.find("max(") != std::string::npos ||
	    lower.find("clamp(") != std::string::npos)
		return false;

	CssCompiledBackground background;
	const auto color = backgroundBaseColor(value);
	if (compiled.declaration == CssDeclarationId::BackgroundImage && color.valid) return false;
	if (color.valid) { background.colorStyle = cssColorStyleValue(color); background.colorAlpha = color.a; }
	const auto layers = splitTopLevel(value, ',');
	if (layers.empty() || layers.size() > 65535) return false;
	background.layerCount = layers.size();
	if (compiled.declaration == CssDeclarationId::Background) {
		const int clip = compileBackgroundClip(value, true);
		if (clip < 0) return false;
		background.clip = clip;
		if (!compileShorthandPlacement(layers, background)) return false;
	}
#if GEA_CSS_BACKGROUND_IMAGES
	std::vector<StyleValues::BackgroundImageLayer> images;
#endif
	for (std::size_t layerIndex = 0; layerIndex < layers.size(); ++layerIndex) {
		const auto &layerValue = layers[layerIndex];
#if GEA_CSS_BACKGROUND_IMAGES
		if (const int image = backgroundUrlImage(layerValue); image >= -1) {
			images.push_back({static_cast<std::uint16_t>(layerIndex), static_cast<std::int16_t>(image)});
			continue;
		}
#endif
		bool matchedLineLayer = false;
		if (compileGradientLineLayer(layerValue, background, matchedLineLayer)) continue;
		if (matchedLineLayer) return false;

		CssCompiledLinearGradient layerGradient;
		if (compileLinearGradientLayerValue(layerValue, layerGradient)) {
			if (background.hasGradient) {
				background.overlayLayer = background.gradientLayer;
				background.overlayGradient = background.gradient;
				background.hasOverlayGradient = 1;
			}
			background.gradientLayer = layerIndex;
			background.gradient = layerGradient;
			background.hasGradient = 1;
			continue;
		}
		const ParsedRadialGradient layerRadial = parseRadialGradient(layerValue);
		if (layerRadial.valid) {
			background.radialLayer = layerIndex;
			background.radialGradient = compileRadialGradientLayer(layerRadial);
			background.hasRadialGradient = 1;
			continue;
		}
		if (toLowerAscii(layerValue).find("var(") != std::string::npos) return false;
	}
#if GEA_CSS_BACKGROUND_IMAGES
	if (!images.empty()) background.imageList = storeBackgroundImageList(images);
#endif
	if (!background.hasGradient && !background.hasRadialGradient && !background.gridAxes && !hasBackgroundImageList(background) &&
	    !color.valid && !(compiled.declaration == CssDeclarationId::Background &&
	        std::all_of(layers.begin(), layers.end(), [](const auto &layer) {
		        const auto words = splitWords(layer);
		        return !words.empty() && std::all_of(words.begin(), words.end(), [](const auto &word) {
			        return word == "none" || backgroundBoxValue(toLowerAscii(word)) >= 0;
		        });
	        })) && lower != "none" && lower != "initial" && lower != "unset" &&
	    !std::all_of(layers.begin(), layers.end(), [](const std::string &layer) { return toLowerAscii(trimCssValue(layer)) == "none"; })) return false;

	const std::uint16_t handle = storeCompiledCssBackground(background);
	if (handle == kNoCompiledCssBackground) return false;
	compiled.values[0] = handle;
	return true;
}

bool compileBackgroundSizeValue(const std::string &value, CssCompiledValue &compiled)
{
	const std::string lower = toLowerAscii(value);
	if (hasDynamicCssValue(lower)) return false;
	const auto layers = splitTopLevel(value, ',');
	if (layers.empty()) return false;
	const auto parts = splitWords(layers[0]);
	if (parts.empty()) return false;
	if (!parseCompiledLengthSpec(parts[0], compiled.lengths[0])) return false;
	if (parts.size() > 1) {
		if (!parseCompiledLengthSpec(parts[1], compiled.lengths[1])) return false;
	} else {
		compiled.lengths[1] = compiled.lengths[0];
	}
	return true;
}

bool compileKeywordValue(CssDeclarationId declaration, const std::string &value, CssCompiledValue &compiled)
{
	switch (declaration) {
	case CssDeclarationId::Display:
		compiled.values[0] = displayValue(value);
		return true;
	case CssDeclarationId::ObjectFit:
		compiled.values[0] = imageFitValue(value);
		return true;
	case CssDeclarationId::FlexDirection:
		compiled.values[0] = flexDirectionValue(value);
		return true;
	case CssDeclarationId::FlexWrap:
		compiled.values[0] = flexWrapValue(value);
		return compiled.values[0] >= 0;
	case CssDeclarationId::AlignItems:
	case CssDeclarationId::JustifyItems:
		compiled.values[0] = selfAlignValue(value, declaration == CssDeclarationId::JustifyItems);
		return compiled.values[0] >= 0;
	case CssDeclarationId::JustifyContent:
	case CssDeclarationId::AlignContent:
		compiled.values[0] = flexAlignValue(value);
		return compiled.values[0] >= 0;
#if GEA_CSS_GRID
	case CssDeclarationId::GridRowStart:
	case CssDeclarationId::GridColumnStart:
	case CssDeclarationId::GridRowEnd:
	case CssDeclarationId::GridColumnEnd: {
		// int32_t is `long` on arm-none-eabi, so the slot cannot bind to int&.
		int line = 0;
		if (!parseGridLine(value, line)) return false;
		compiled.values[0] = line;
		return true;
	}
#endif
	case CssDeclarationId::JustifySelf:
		compiled.values[0] = justifySelfValue(value);
		return compiled.values[0] >= -1;
	case CssDeclarationId::AlignSelf:
		compiled.values[0] = alignSelfValue(value);
		return compiled.values[0] >= -1;
	case CssDeclarationId::Position:
		compiled.values[0] = positionValue(value);
		return true;
	case CssDeclarationId::TextAlign:
		compiled.values[0] = textAlignValue(value);
		return true;
	case CssDeclarationId::TextAlignLast:
		compiled.values[0] = textAlignLastValue(value);
		return true;
	case CssDeclarationId::TextWrap:
	case CssDeclarationId::TextWrapStyle:
		compiled.values[0] = textWrapStyleValue(value, declaration == CssDeclarationId::TextWrap);
		return compiled.values[0] >= 0;
	case CssDeclarationId::VerticalAlign:
		compiled.values[0] = verticalAlignValue(value);
		return compiled.values[0] >= 0;
	case CssDeclarationId::TextDecoration:
		compiled.values[0] = textDecorationValue(value);
		return true;
	case CssDeclarationId::TextTransform:
		compiled.values[0] = textTransformValue(value);
		return true;
	case CssDeclarationId::WhiteSpace:
		compiled.values[0] = whiteSpaceValue(value);
		return true;
	case CssDeclarationId::TextOverflow:
		compiled.values[0] = textOverflowValue(value);
		return true;
#if GEA_CSS_TRANSFORMS
	case CssDeclarationId::TransformStyle: {
		const auto lower = toLowerAscii(trimCssValue(value));
		if (lower != "flat" && lower != "preserve-3d") return false;
		compiled.values[0] = lower == "preserve-3d";
		return true;
	}
#endif
	case CssDeclarationId::Visibility:
		compiled.values[0] = visibilityValue(value);
		return compiled.values[0] >= 0;
	case CssDeclarationId::BackfaceVisibility:
		compiled.values[0] = backfaceValue(value);
		return true;
	case CssDeclarationId::PointerEvents:
		compiled.values[0] = pointerEventsValue(value);
		return true;
	case CssDeclarationId::Overflow:
	case CssDeclarationId::OverflowX:
	case CssDeclarationId::OverflowY:
		compiled.values[0] = overflowValue(value);
		return compiled.values[0] >= 0;
	case CssDeclarationId::FontFamily: {
		compiled.values[0] = fontFamilyValue(value);
		return true;
	}
	case CssDeclarationId::FontStretch:
		compiled.values[0] = fontStretchValue(value);
		return compiled.values[0] > 0;
	case CssDeclarationId::FontWeight:
		compiled.values[0] = fontWeightValue(value);
		return true;
	default:
		return false;
	}
}

bool compileTransformLength(const std::string &value, CssLengthSpec &out)
{
	return parseCompiledLengthSpec(value, out);
}

bool compileTransformValue(const std::string &value, CssCompiledValue &compiled)
{
	TransformRotationProduct rotations;
	compiled.values[3] = compiled.values[4] = compiled.values[5] = 1000;
	std::size_t i = 0;
	bool sawTransform = false;
	while (i < value.size()) {
		while (i < value.size() && static_cast<unsigned char>(value[i]) <= ' ') ++i;
		const std::size_t nameStart = i;
		while (i < value.size() && (std::isalpha(static_cast<unsigned char>(value[i])) || value[i] == '3')) ++i;
		if (i == nameStart) {
			while (i < value.size() && static_cast<unsigned char>(value[i]) <= ' ') ++i;
			if (i >= value.size()) break;
			return false;
		}
		while (i < value.size() && static_cast<unsigned char>(value[i]) <= ' ') ++i;
		if (i >= value.size() || value[i] != '(') return false;
		const std::string name = toLowerAscii(value.substr(nameStart, i - nameStart));
		const std::size_t argStart = ++i;
		int depth = 1;
		while (i < value.size() && depth > 0) {
			if (value[i] == '(') depth++;
			else if (value[i] == ')') depth--;
			++i;
		}
		if (depth != 0) return false;
		const std::string arg = value.substr(argStart, i - argStart - 1);
		const auto args = splitTopLevel(arg, ',');
		const int axes = name == "translatex" ? 1 : name == "translatey" ? 2 : name == "translatez" ? 4 :
		    (name == "translate" || name == "translate3d") ? ((1 << std::min<std::size_t>(3, args.size())) - 1) : 0;
		compiled.flags = (compiled.flags & ~(axes << 10)) | ((compiled.flags & 7) ? 0 : (axes << 10));
		sawTransform = true;

		if (name == "rotate" || name == "rotatez" || name == "rotatex" || name == "rotatey" || name == "rotate3d") {
			if (!rotations.append(name, arg)) return false;
			int x=0, y=0, z=0;
			rotations.angles(x, y, z);
			compiled.values[0] = x; compiled.values[1] = y; compiled.values[2] = z;
			compiled.flags |= 7;
		} else if (name == "translatex") {
			if (!compileTransformLength(arg, compiled.lengths[0])) return false;
			compiled.flags |= 1u << 3;
		} else if (name == "translatey") {
			if (!compileTransformLength(arg, compiled.lengths[1])) return false;
			compiled.flags |= 1u << 4;
		} else if (name == "translatez") {
			if (!compileTransformLength(arg, compiled.lengths[2])) return false;
			compiled.flags |= 1u << 5;
		} else if (name == "translate" || name == "translate3d") {
			if (args.empty()) return false;
			if (!compileTransformLength(args[0], compiled.lengths[0])) return false;
			compiled.flags |= 1u << 3;
			if (args.size() > 1) {
				if (!compileTransformLength(args[1], compiled.lengths[1])) return false;
				compiled.flags |= 1u << 4;
			}
			if (args.size() > 2) {
				if (!compileTransformLength(args[2], compiled.lengths[2])) return false;
				compiled.flags |= 1u << 5;
			}
		} else if (name == "scale") {
			if (hasDynamicCssValue(arg)) return false;
			const int sx = parseScalePermille(args.empty() ? arg : args[0]);
			const int sy = parseScalePermille(args.size() > 1 ? args[1] : (args.empty() ? arg : args[0]));
			compiled.values[3] = multiplyScalePermille(compiled.values[3], sx);
			compiled.values[4] = multiplyScalePermille(compiled.values[4], sy);
			compiled.flags |= (1u << 8) | (1u << 9);
		} else if (name == "scale3d") {
			if (hasDynamicCssValue(arg) || args.size() != 3) return false;
			compiled.values[3] = multiplyScalePermille(compiled.values[3], parseScalePermille(args[0]));
			compiled.values[4] = multiplyScalePermille(compiled.values[4], parseScalePermille(args[1]));
			compiled.values[5] = multiplyScalePermille(compiled.values[5], parseScalePermille(args[2]));
			compiled.flags |= (1u << 8) | (1u << 9) | (1u << 13);
		} else if (name == "scalex") {
			if (hasDynamicCssValue(arg)) return false;
			compiled.values[3] = multiplyScalePermille(compiled.values[3], parseScalePermille(arg));
			compiled.flags |= 1u << 8;
		} else if (name == "scaley") {
			if (hasDynamicCssValue(arg)) return false;
			compiled.values[4] = multiplyScalePermille(compiled.values[4], parseScalePermille(arg));
			compiled.flags |= 1u << 9;
		} else if (name == "scalez") {
			if (hasDynamicCssValue(arg)) return false;
			compiled.values[5] = multiplyScalePermille(compiled.values[5], parseScalePermille(arg));
			compiled.flags |= 1u << 13;
		} else {
			return false;
		}
	}
	return sawTransform;
}

bool individualTranslateFunction(const std::string &raw, std::string &function)
{
	const std::string value = toLowerAscii(trimCssValue(raw));
	if (value == "none") { function = "none"; return true; }
	const auto parts = splitWords(value);
	if (parts.empty() || parts.size() > 3) return false;
	for (std::size_t i = 0; i < parts.size(); ++i) {
		CssLengthSpec length;
		if (!parseCompiledLengthSpec(parts[i], length) || length.unit == CssLengthUnit::Auto ||
		    (length.unit == CssLengthUnit::Raw && length.value != 0) ||
		    (i == 2 && length.unit == CssLengthUnit::Percent)) return false;
		// Expression evaluation currently uses the containing block as its percent
		// basis. Do not accept an expression that would silently translate against
		// that wrong box; bare percentages retain their own-box percentage slots.
		if (length.unit == CssLengthUnit::Expression &&
		    lengthDependsOnInput(length, -1, CssLengthUnit::Percent)) return false;
	}
	function = "translate3d(" + parts[0] + "," + (parts.size() > 1 ? parts[1] : "0") + "," + (parts.size() > 2 ? parts[2] : "0") + ")";
	return true;
}

std::uint16_t storeCompiledCssValue(const CssCompiledValue &compiled)
{
	if (compiled.kind == CssCompiledKind::None) return kNoCompiledCssValue;
	auto &list = compiledCssValues();
	if (list.size() >= kNoCompiledCssValue) return kNoCompiledCssValue;
	list.push_back(compiled);
	return static_cast<std::uint16_t>(list.size() - 1);
}

std::uint16_t compileCustomPropertyValue(const CssText &rawValue)
{
	if (rawValue.empty()) return kNoCompiledCssValue;
	const std::string value = rawValue.trimmedStr();
	if (value.empty()) return kNoCompiledCssValue;

	CssCompiledValue compiled;
	compiled.declaration = CssDeclarationId::Custom;

	const CachedCssColor color = cachedCssColorForValue(value);
	if (color.valid) {
		compiled.kind = CssCompiledKind::Color;
		compiled.values[0] = color.styleColor;
		compiled.values[1] = color.nativeColor;
		compiled.values[2] = color.alpha;
		return storeCompiledCssValue(compiled);
	}

	CssLengthSpec length;
	if (parseCompiledLengthSpec(value, length)) {
		compiled.kind = CssCompiledKind::Length;
		compiled.lengths[0] = length;
		return storeCompiledCssValue(compiled);
	}

	return kNoCompiledCssValue;
}

std::uint16_t compileCssValue(CssDeclarationId declaration, const CssText &rawValue)
{
	if (declaration == CssDeclarationId::Unknown || declaration == CssDeclarationId::Custom || rawValue.empty())
		return kNoCompiledCssValue;
	if (static_cast<std::uint32_t>(GEA_COMPILED_CSS_VALUE_MASK) == 0u) return kNoCompiledCssValue;

	const std::string value = rawValue.trimmedStr();
	if (value.empty()) return kNoCompiledCssValue;
	const bool hasVar = rawValue.hasVarReference();

	CssCompiledValue compiled;
	compiled.declaration = declaration;

	if (backgroundPlacementProperty(declaration) != Property::Count && !hasVar) {
		const int handle = compileBackgroundPlacement(declaration, value);
		if (handle < -1) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::DirectProperty;
		compiled.values[0] = static_cast<int>(backgroundPlacementProperty(declaration));
		compiled.values[1] = handle;
		return storeCompiledCssValue(compiled);
	}

	if (declaration == CssDeclarationId::Ignored ||
	    declaration == CssDeclarationId::Content ||
	    declaration == CssDeclarationId::Animation) {
		compiled.kind = CssCompiledKind::Noop;
		return storeCompiledCssValue(compiled);
	}

	if ((declaration == CssDeclarationId::Margin || declaration == CssDeclarationId::MarginTop ||
	     declaration == CssDeclarationId::MarginRight || declaration == CssDeclarationId::MarginBottom ||
	     declaration == CssDeclarationId::MarginLeft) && value.find("auto") != std::string::npos)
		return kNoCompiledCssValue;

	if (declaration == CssDeclarationId::BackgroundClip && !hasVar) {
		const int clip = compileBackgroundClip(value);
		if (clip < 0) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::DirectProperty;
		compiled.values[0] = static_cast<int>(Property::BackgroundClip);
		compiled.values[1] = clip;
		return storeCompiledCssValue(compiled);
	}
#if GEA_CSS_BACKGROUND_BLEND
	if (declaration == CssDeclarationId::BackgroundBlendMode && !hasVar) {
		const int blend = compileBackgroundBlendMode(value);
		if (blend < 0) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::DirectProperty;
		compiled.values[0] = static_cast<int>(Property::BackgroundBlendMode);
		compiled.values[1] = blend;
		return storeCompiledCssValue(compiled);
	}
#endif

	StaticStylePropertyValue clampWrites[kDirectPropertyGroupCapacity];
	int clampCount = hasVar ? -1 : lineClampWrites(declaration, value, clampWrites);
	if (clampCount < 0 && !hasVar) clampCount = multicolWrites(declaration, value, clampWrites);
#if GEA_CSS_TEXT_EMPHASIS
	if (clampCount < 0 && !hasVar) clampCount = textEmphasisWrites(declaration, value, clampWrites);
#endif
#if GEA_CSS_TEXT_FILL_COLOR
	if (clampCount < 0 && !hasVar) clampCount = textFillWrites(declaration, value, clampWrites);
#endif
#if GEA_CSS_BORDER_IMAGE
	if (clampCount < 0 && !hasVar) clampCount = borderImageWrites(declaration, value, clampWrites);
#endif
	if (const int count = clampCount; count >= 0) {
		if (count == 0) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::DirectPropertyGroup;
		compiled.aux = static_cast<std::uint8_t>(count);
		for (int i = 0; i < count; ++i) {
			compiled.values[i * 2] = static_cast<int>(clampWrites[i].property);
			compiled.values[1 + i * 2] = clampWrites[i].value;
		}
		return storeCompiledCssValue(compiled);
	}

	if (declaration == CssDeclarationId::MarginTrim && !hasVar) {
		const int flags = marginTrimValue(value);
		if (flags < 0) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::DirectProperty;
		compiled.values[0] = static_cast<int>(Property::MarginTrim);
		compiled.values[1] = flags;
		return storeCompiledCssValue(compiled);
	}

	if (declaration == CssDeclarationId::Contain && !hasVar) {
		const int flags = containmentValue(value);
		if (flags < 0) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::DirectProperty;
		compiled.values[0] = static_cast<int>(Property::Containment);
		compiled.values[1] = flags;
		return storeCompiledCssValue(compiled);
	}

	if ((declaration == CssDeclarationId::Order || declaration == CssDeclarationId::FlexLineCount) && !hasVar) {
		int order = 0;
		if (!parseOrder(value, order) || (declaration == CssDeclarationId::FlexLineCount && order < 1)) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::DirectProperty;
		compiled.values[0] = static_cast<int>(declaration == CssDeclarationId::Order ? Property::Order : Property::FlexLineCount);
		compiled.values[1] = order;
		return storeCompiledCssValue(compiled);
	}

	Property alignProperty, justifyProperty;
	if (!hasVar && alignmentShorthandProperties(declaration, alignProperty, justifyProperty)) {
		int align, justify;
		if (!parseAlignmentShorthand(declaration, value, align, justify)) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::DirectPropertyGroup;
		compiled.aux = 2;
		compiled.values[0] = static_cast<int>(alignProperty); compiled.values[1] = align;
		compiled.values[2] = static_cast<int>(justifyProperty); compiled.values[3] = justify;
		return storeCompiledCssValue(compiled);
	}

	if (!hasVar && compiledCssValueFeatureEnabled(kCssCompiledFeatureKeyword) && compileKeywordValue(declaration, value, compiled)) {
		compiled.kind = CssCompiledKind::Keyword;
		return storeCompiledCssValue(compiled);
	}

	switch (declaration) {
	case CssDeclarationId::Opacity:
		if (hasVar) return kNoCompiledCssValue;
		if (!compiledCssValueFeatureEnabled(kCssCompiledFeatureOpacity)) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::Opacity;
		compiled.values[0] = parseOpacity(value);
		return storeCompiledCssValue(compiled);
	case CssDeclarationId::ZIndex:
		if (hasVar || !compiledCssValueFeatureEnabled(kCssCompiledFeatureNumber)) return kNoCompiledCssValue;
	{
		// int32_t is `long` on arm-none-eabi, so the slot cannot bind to int&.
		int zIndex = 0;
		if (!parseZIndex(value, zIndex)) return kNoCompiledCssValue;
		compiled.values[0] = zIndex;
	}
		compiled.kind = CssCompiledKind::Number;
		return storeCompiledCssValue(compiled);
	case CssDeclarationId::FlexGrow:
	case CssDeclarationId::FlexShrink:
	case CssDeclarationId::FontWeight:
		if (hasVar) return kNoCompiledCssValue;
		if (!compiledCssValueFeatureEnabled(kCssCompiledFeatureNumber)) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::Number;
		compiled.values[0] = declaration == CssDeclarationId::FontWeight
		                         ? fontWeightValue(value)
		                         : rawNumber(std::strtod(value.c_str(), nullptr));
		return storeCompiledCssValue(compiled);
	case CssDeclarationId::Flex:
		if (hasVar) return kNoCompiledCssValue;
		if (!compiledCssValueFeatureEnabled(kCssCompiledFeatureNumber) ||
		    !compiledCssValueFeatureEnabled(kCssCompiledFeatureLength))
			return kNoCompiledCssValue;
		if (!compileFlexShorthandValue(value, compiled)) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::Flex;
		return storeCompiledCssValue(compiled);
	case CssDeclarationId::FlexBasis:
		if (hasVar) return kNoCompiledCssValue;
		if (!compiledCssValueFeatureEnabled(kCssCompiledFeatureLength)) return kNoCompiledCssValue;
		if (!compileFlexBasisValue(value, compiled)) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::FlexBasis;
		return storeCompiledCssValue(compiled);
	case CssDeclarationId::Color:
	case CssDeclarationId::BackgroundColor:
	case CssDeclarationId::ActiveBackgroundColor:
	case CssDeclarationId::BorderColor:
	case CssDeclarationId::BorderTopColor:
	case CssDeclarationId::BorderRightColor:
	case CssDeclarationId::BorderBottomColor:
	case CssDeclarationId::BorderLeftColor:
		if (!compiledCssValueFeatureEnabled(kCssCompiledFeatureColor)) return kNoCompiledCssValue;
		if (hasVar) {
			if (!compileColorVarValue(value, compiled)) return kNoCompiledCssValue;
			compiled.kind = CssCompiledKind::ColorVar;
		} else {
			if (!compileSimpleColor(value, compiled)) return kNoCompiledCssValue;
			compiled.kind = CssCompiledKind::Color;
		}
		return storeCompiledCssValue(compiled);
	case CssDeclarationId::Background:
		// The color-only shortcut resets every other background longhand. It
		// applies only to a complete color token, never a shorthand whose next
		// token supplies a clip/origin/repeat value.
		if (compiledCssValueFeatureEnabled(kCssCompiledFeatureColor) && splitWords(value).size() == 1) {
			if (hasVar) {
				if (compileColorVarValue(value, compiled)) {
					compiled.kind = CssCompiledKind::ColorVar;
					return storeCompiledCssValue(compiled);
				}
			} else if (compileSimpleColor(value, compiled)) {
				compiled.kind = CssCompiledKind::Color;
				return storeCompiledCssValue(compiled);
			}
		}
		[[fallthrough]];
	case CssDeclarationId::BackgroundImage:
		if (!compiledCssValueFeatureEnabled(kCssCompiledFeatureBackground)) return kNoCompiledCssValue;
		if (hasVar && !compiledCssValueFeatureEnabled(kCssCompiledFeatureColor)) return kNoCompiledCssValue;
		if (!compileBackgroundValue(value, compiled)) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::Background;
		return storeCompiledCssValue(compiled);
	case CssDeclarationId::BackgroundSize:
		if (hasVar) return kNoCompiledCssValue;
		if (!compiledCssValueFeatureEnabled(kCssCompiledFeatureBackground)) return kNoCompiledCssValue;
		if (!compileBackgroundSizeValue(value, compiled)) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::BackgroundSize;
		return storeCompiledCssValue(compiled);
	case CssDeclarationId::MaskImage:
		if (hasVar) return kNoCompiledCssValue;
		if (!compiledCssValueFeatureEnabled(kCssCompiledFeatureLength)) return kNoCompiledCssValue;
		if (!compileRightFadeMaskWidthValue(value, compiled)) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::Length;
		return storeCompiledCssValue(compiled);
	case CssDeclarationId::Border:
		if (hasVar) return kNoCompiledCssValue;
		if (!compiledCssValueFeatureEnabled(kCssCompiledFeatureLength)) return kNoCompiledCssValue;
		if (!compileBorderShorthandValue(value, compiled)) return kNoCompiledCssValue;
		if (compiled.aux != 0 && !compiledCssValueFeatureEnabled(kCssCompiledFeatureColor))
			return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::BorderShorthand;
		return storeCompiledCssValue(compiled);
	case CssDeclarationId::BorderTop:
	case CssDeclarationId::BorderRight:
	case CssDeclarationId::BorderBottom:
	case CssDeclarationId::BorderLeft:
		if (hasVar) return kNoCompiledCssValue;
		if (!compiledCssValueFeatureEnabled(kCssCompiledFeatureLength)) return kNoCompiledCssValue;
		if (!compileBorderShorthandValue(value, compiled)) return kNoCompiledCssValue;
		if (compiled.aux != 0 && !compiledCssValueFeatureEnabled(kCssCompiledFeatureColor))
			return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::BorderSideShorthand;
		return storeCompiledCssValue(compiled);
	case CssDeclarationId::BorderRadius:
		if (hasVar) return kNoCompiledCssValue;
		if (!compiledCssValueFeatureEnabled(kCssCompiledFeatureLength)) return kNoCompiledCssValue;
		if (!compileBorderRadiusValue(value, compiled)) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::BorderRadius;
		return storeCompiledCssValue(compiled);
	case CssDeclarationId::BorderTopLeftRadius:
	case CssDeclarationId::BorderTopRightRadius:
	case CssDeclarationId::BorderBottomRightRadius:
	case CssDeclarationId::BorderBottomLeftRadius:
		if (!compiledCssValueFeatureEnabled(kCssCompiledFeatureLength)) return kNoCompiledCssValue;
		if (!parseCompiledLengthSpec(value, compiled.lengths[0])) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::BorderRadius;
		return storeCompiledCssValue(compiled);
	case CssDeclarationId::Width:
	case CssDeclarationId::Height:
		if (!compiledCssValueFeatureEnabled(kCssCompiledFeatureSize)) return kNoCompiledCssValue;
		if (!parseCompiledLengthSpec(value, compiled.lengths[0], true)) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::Size;
		return storeCompiledCssValue(compiled);
	case CssDeclarationId::Top:
	case CssDeclarationId::Right:
	case CssDeclarationId::Bottom:
	case CssDeclarationId::Left:
		if (!compiledCssValueFeatureEnabled(kCssCompiledFeaturePosition)) return kNoCompiledCssValue;
		if (!parseCompiledLengthSpec(value, compiled.lengths[0])) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::PositionOffset;
		return storeCompiledCssValue(compiled);
	case CssDeclarationId::Padding:
	case CssDeclarationId::Margin:
	case CssDeclarationId::Inset:
		if (hasVar) return kNoCompiledCssValue;
		if (!compiledCssValueFeatureEnabled(kCssCompiledFeatureBox)) return kNoCompiledCssValue;
		if (!compileBoxLengthSpecs(value, compiled)) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::Box;
		return storeCompiledCssValue(compiled);
	case CssDeclarationId::BorderWidth:
		if (!compiledCssValueFeatureEnabled(kCssCompiledFeatureLength)) return kNoCompiledCssValue;
		if (!compileBorderWidthBox(value, compiled)) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::Box;
		return storeCompiledCssValue(compiled);

	case CssDeclarationId::MaxWidth:
	case CssDeclarationId::MaxHeight:
		if (value == "none") {
			compiled.kind = CssCompiledKind::Length;
			compiled.lengths[0].unit = CssLengthUnit::Raw;
			compiled.lengths[0].value = kUnset;
			return storeCompiledCssValue(compiled);
		}
		[[fallthrough]];
	case CssDeclarationId::MinWidth:
	case CssDeclarationId::MinHeight:
	case CssDeclarationId::PaddingTop:
	case CssDeclarationId::PaddingRight:
	case CssDeclarationId::PaddingBottom:
	case CssDeclarationId::PaddingLeft:
	case CssDeclarationId::MarginTop:
	case CssDeclarationId::MarginRight:
	case CssDeclarationId::MarginBottom:
	case CssDeclarationId::MarginLeft:
	case CssDeclarationId::BorderTopWidth:
	case CssDeclarationId::BorderRightWidth:
	case CssDeclarationId::BorderBottomWidth:
	case CssDeclarationId::BorderLeftWidth:
	case CssDeclarationId::FontSize:
#if GEA_CSS_TRANSFORMS
	case CssDeclarationId::Perspective:
#endif
		// All preceding length declarations share this body. Only Perspective
		// itself is conditional; otherwise font-size/padding/min-size fall
		// through into the unrelated LineHeight compiler when transforms are off.
		if (isBorderWidthDeclaration(declaration) && isNegativeLengthLiteral(value)) return kNoCompiledCssValue;
		if (!compiledCssValueFeatureEnabled(kCssCompiledFeatureLength)) return kNoCompiledCssValue;
		if (!parseCompiledLengthSpec(value, compiled.lengths[0])) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::Length;
		return storeCompiledCssValue(compiled);
	case CssDeclarationId::LineHeight:
		if (hasVar) return kNoCompiledCssValue;
		if (!compiledCssValueFeatureEnabled(kCssCompiledFeatureLength)) return kNoCompiledCssValue;
		if (!compileLineHeightValue(value, compiled)) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::LineHeight;
		return storeCompiledCssValue(compiled);
#if GEA_CSS_TRANSFORMS
	case CssDeclarationId::TransformOrigin:
	case CssDeclarationId::PerspectiveOrigin: {
		if (hasVar) return kNoCompiledCssValue;
		if (!compiledCssValueFeatureEnabled(kCssCompiledFeatureOrigin)) return kNoCompiledCssValue;
		const auto parts = splitWords(value);
		compiled.kind = CssCompiledKind::OriginPair;
		compiled.values[0] = parseOriginPart(parts.empty() ? "" : parts[0], 500);
		compiled.values[1] = parseOriginPart(parts.size() < 2 ? "" : parts[1], 500);
		return storeCompiledCssValue(compiled);
	}
	case CssDeclarationId::Rotate: {
		if (hasVar || !compiledCssValueFeatureEnabled(kCssCompiledFeatureTransformScalar)) return kNoCompiledCssValue;
		IndividualRotation rotation;
		if (!parseIndividualRotation(value, rotation)) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::Rotate;
		compiled.aux = toLowerAscii(trimCssValue(value)) != "none";
		compiled.values[0] = rotation.angle;
		compiled.values[1] = rotation.x; compiled.values[2] = rotation.y; compiled.values[3] = rotation.z;
		return storeCompiledCssValue(compiled);
	}
	case CssDeclarationId::Scale: {
		if (hasVar || !compiledCssValueFeatureEnabled(kCssCompiledFeatureTransformScalar)) return kNoCompiledCssValue;
		int scale[3]; if (!parseIndividualScale(value, scale)) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::Scale;
		compiled.aux = toLowerAscii(trimCssValue(value)) != "none";
		for (int i = 0; i < 3; ++i) compiled.values[i] = scale[i];
		return storeCompiledCssValue(compiled);
	}
	case CssDeclarationId::Translate: {
		if (hasVar || !compiledCssValueFeatureEnabled(kCssCompiledFeatureTransform)) return kNoCompiledCssValue;
		std::string function;
		if (!individualTranslateFunction(value, function)) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::Transform;
		compiled.values[3] = compiled.values[4] = 1000;
		if (function != "none" && !compileTransformValue(function, compiled)) return kNoCompiledCssValue;
		return storeCompiledCssValue(compiled);
	}
	case CssDeclarationId::Transform: {
		if (!compiledCssValueFeatureEnabled(kCssCompiledFeatureTransform)) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::Transform;
		compiled.values[3] = 1000;
		compiled.values[4] = 1000;
		if (!compileTransformValue(value, compiled)) return kNoCompiledCssValue;
		return storeCompiledCssValue(compiled);
	}
#endif
	case CssDeclarationId::Filter:
		if (hasVar && toLowerAscii(value).find("blur(") == std::string::npos) return kNoCompiledCssValue;
		if (!compiledCssValueFeatureEnabled(kCssCompiledFeatureEffects)) return kNoCompiledCssValue;
		if (!compileFilterBlurValue(value, compiled)) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::FilterBlur;
		return storeCompiledCssValue(compiled);
	case CssDeclarationId::BoxShadow:
		if (!compiledCssValueFeatureEnabled(kCssCompiledFeatureEffects)) return kNoCompiledCssValue;
		if (hasDynamicCssValue(value)) return kNoCompiledCssValue;
		if (!compileBoxShadowValue(value, compiled)) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::BoxShadow;
		return storeCompiledCssValue(compiled);
#if GEA_CSS_GRID
	case CssDeclarationId::GridTemplateColumns:
	case CssDeclarationId::GridTemplateRows:
		if (hasVar) return kNoCompiledCssValue;
		if (!compiledCssValueFeatureEnabled(kCssCompiledFeatureGridTemplate)) return kNoCompiledCssValue;
		if (!compileGridTemplateValue(value, compiled)) return kNoCompiledCssValue;
		compiled.kind = CssCompiledKind::GridTemplate;
		return storeCompiledCssValue(compiled);
#endif
	default:
		return kNoCompiledCssValue;
	}
}

bool styleApplyInvalidationSuppressed()
{
	return treeState().styleInvalidationSuppressionDepth > 0;
}

void markNodeDisplayCommandsDirtyForStyleApply(int nodeId)
{
	if (styleApplyInvalidationSuppressed()) return;
	Tree::instance().markNodeDisplayCommandsDirty(nodeId);
}

void markDisplayListDirtyForStyleApply()
{
	if (styleApplyInvalidationSuppressed()) return;
	Tree::instance().markDisplayListDirty();
}

void applyCompiledGridTemplateValue(NodeHandle node, const CssCompiledGridTemplate &grid, bool columns)
{
#if GEA_CSS_GRID
	if (!node) return;
	const int nodeId = node.id();
	Node &target = treeState().nodes[nodeId];
	const LengthAxis axis = columns ? LengthAxis::Horizontal : LengthAxis::Vertical;
	RareStyle &rs = rstyleMut(target.mutableStyle());
	int8_t *types = columns ? rs.grid_column_type : rs.grid_row_type;
	int16_t *values = columns ? rs.grid_column_value : rs.grid_row_value;
	int8_t &count = columns ? rs.grid_column_count : rs.grid_row_count;
	for (int i = 0; i < kMaxGridTracks; ++i) {
		types[i] = 0;
		values[i] = 0;
	}
	const int trackCount = std::min<int>(grid.count, kMaxGridTracks);
	for (int i = 0; i < trackCount; ++i) {
		const CssCompiledGridTrack &track = grid.tracks[i];
		types[i] = track.type;
		values[i] = track.type == 1
		    ? static_cast<std::int16_t>(resolveCompiledLengthForNode(track.length, nodeId, axis))
		    : track.value;
	}
	count = static_cast<std::int8_t>(trackCount);
	(columns ? rs.grid_column_repeat : rs.grid_row_repeat) = grid.autoRepeat;
	target.render.dirty = 1;
	target.render.layout_dirty = 1;
#if GEA_CSS_SCROLLING
	target.render.non_scroll_dirty = 1;
#endif
	markDisplayListDirtyForStyleApply();
#endif
}

int g_resolvedFontNode = -1;
int g_resolvedLineHeightNode = -1;
bool isLineHeightProperty(Property property)
{
	return property == Property::LineHeight || property == Property::LineHeightExpression || property == Property::LineHeightMultiplier;
}

bool isFontMetricProperty(Property property)
{
	return property == Property::FontId || property == Property::FontSize || property == Property::FontWeight || property == Property::FontStretch;
}

void applyGridTemplateValue(NodeHandle node, const std::string &value, bool columns)
{
	CssCompiledGridTemplate grid;
	if (parseGridTemplateSpec(value, grid)) applyCompiledGridTemplateValue(node, grid, columns);
}

bool setClassRuleValueFastUnchecked(Node &target, Property property, int value)
{
	if (g_resolvedFontNode >= 0 && isFontMetricProperty(property) &&
	    &target == &treeState().nodes[g_resolvedFontNode]) return true;
	if (g_resolvedLineHeightNode >= 0 && isLineHeightProperty(property) &&
	    &target == &treeState().nodes[g_resolvedLineHeightNode]) return true;
	ComputedStyle &style = target.mutableStyle();
	switch (property) {
	case Property::Display:
#if GEA_CSS_DISPLAY_EXPLICIT
		style.display_explicit = kDisplayExplicit | ((value >> kDisplayFlagShift) & 7);
#endif
		style.display = value & kDisplayKindMask;
#if GEA_CSS_TABLES
		if (const int role = (value >> kTableRoleShift) & 15; role != tableRole(style)) {
			style.table_part = role != 0;
			rstyleMut(style).table_role = role;
		}
#endif
		return true;
#if GEA_CSS_FLEX_DIRECTION
	case Property::FlexDirection:
		style.flex_direction_explicit = 1;
		style.flex_direction = value;
		return true;
#endif
#if GEA_CSS_FLEX_WRAP
	case Property::FlexWrap: style.flex_wrap = value; return true;
#endif
#if GEA_CSS_FLEX_LINE_COUNT
	case Property::FlexLineCount: rstyleMut(style).flex_line_count = value; return true;
#endif
#if GEA_CSS_BACKGROUND_LAYERS
	case Property::BackgroundClip: rstyleMut(style).bg_clip = value; return true;
	case Property::BackgroundSizeList: rstyleMut(style).bg_size_list = value; return true;
	case Property::BackgroundPositionList: rstyleMut(style).bg_position_list = value; return true;
	case Property::BackgroundRepeatList: rstyleMut(style).bg_repeat_list = value; return true;
	case Property::BackgroundAttachmentList: rstyleMut(style).bg_attachment_list = value; return true;
	case Property::BackgroundOriginList: rstyleMut(style).bg_origin_list = value; return true;
#endif
#if GEA_CSS_BACKGROUND_BLEND
	case Property::BackgroundBlendMode: rstyleMut(style).bg_blend = value; return true;
#endif
#if GEA_CSS_BORDER_IMAGE
	case Property::BorderImageSource: rstyleMut(style).border_image_source = value; return true;
	case Property::BorderImageSlice: rstyleMut(style).border_image_slice = value; return true;
	case Property::BorderImageWidth: rstyleMut(style).border_image_width = value; return true;
	case Property::BorderImageOutset: rstyleMut(style).border_image_outset = value; return true;
	case Property::BorderImageRepeat: rstyleMut(style).border_image_repeat = value; return true;
#endif

#if GEA_CSS_CONTAINMENT
	case Property::Containment: rstyleMut(style).containment = value; return true;
#endif
#if GEA_CSS_JUSTIFY_CONTENT
	case Property::JustifyContent: style.justify_content = value; return true;
#endif
#if GEA_CSS_ALIGN_ITEMS
	case Property::AlignItems: style.align_items = value; return true;
#endif
#if GEA_CSS_JUSTIFY_ITEMS
	case Property::JustifyItems: style.justify_items = value; return true;
#endif
#if GEA_CSS_ALIGN_CONTENT
	case Property::AlignContent: style.align_content = value; return true;
#endif
#if GEA_CSS_ALIGN_SELF
	case Property::AlignSelf: style.align_self = value; return true;
#endif
#if GEA_CSS_JUSTIFY_SELF
	case Property::JustifySelf: rstyleMut(style).justify_self = value; return true;
#endif
#if GEA_CSS_GRID
	case Property::GridRowStart: rstyleMut(style).grid_line[0] = value; return true;
	case Property::GridColumnStart: rstyleMut(style).grid_line[1] = value; return true;
	case Property::GridRowEnd: rstyleMut(style).grid_line[2] = value; return true;
	case Property::GridColumnEnd: rstyleMut(style).grid_line[3] = value; return true;
#endif
#if GEA_CSS_BOX_SIZING
	case Property::BoxSizing: style.box_sizing = value; return true;
#endif
#if GEA_CSS_FLOATS
	case Property::Float: style.float_side = value; return true;
#endif
#if GEA_CSS_ASPECT_RATIO
	case Property::AspectRatio: rstyleMut(style).aspect_ratio = value; return true;
#endif
#if GEA_CSS_MARGIN_TRIM
	case Property::MarginTrim: rstyleMut(style).margin_trim = value; return true;
#if GEA_CSS_TABLES
	case Property::BorderSpacing: rstyleMut(style).border_spacing_x = value & 0xffff; rstyleMut(style).border_spacing_y = value >> 16; return true;
	case Property::BorderCollapse: rstyleMut(style).border_collapse = value; return true;
#endif
#endif
#if GEA_CSS_LINE_CLAMP
	case Property::MaxLines: rstyleMut(style).max_lines = static_cast<uint8_t>(value); return true;
	case Property::BlockEllipsisString: rstyleMut(style).block_ellipsis = static_cast<uint16_t>(value); return true;
#endif
#if GEA_CSS_MULTICOL
	case Property::ColumnCount: rstyleMut(style).column_count = static_cast<uint8_t>(value); return true;
	case Property::ColumnWidth: rstyleMut(style).column_width = static_cast<int16_t>(value); return true;
#endif
#if GEA_CSS_LINE_CLAMP || GEA_CSS_MULTICOL
	case Property::LineClampContinue:
	case Property::BlockEllipsis:
	case Property::ColumnCountSet:
	case Property::ColumnWidthSet:
	case Property::ColumnFillAuto:
	case Property::LineClampDiscard:
	case Property::LineClampAuto:
	case Property::ColumnSpanAll: {
		const int bit = lineClampFlagBit(property);
		auto &flags = rstyleMut(style).line_clamp_flags;
		flags = static_cast<uint8_t>(value ? flags | bit : flags & ~bit);
		return true;
	}
#endif
#if GEA_CSS_MULTICOL
	case Property::BreakBeforeColumn:
	case Property::BreakAfterColumn: {
		const int bit = property == Property::BreakBeforeColumn ? 1 : 2;
		auto &flags = rstyleMut(style).break_flags;
		flags = static_cast<uint8_t>(value ? flags | bit : flags & ~bit);
		return true;
	}
#endif
#if GEA_CSS_FLOATS
	case Property::Clear: style.clear_side = value; return true;
#endif
#if GEA_CSS_WRITING_MODE
	case Property::WritingMode:
		if (value > 0) treeState().verticalWritingSeen = true;
		style.writing_mode = value;
		return true;
	case Property::Direction:
		if (value == 1) treeState().rtlSeen = true;
		style.direction = value;
		return true;
#endif
#if GEA_CSS_AXIS_GAP
	case Property::RowGap: style.row_gap = value; return true;
#endif
#if GEA_CSS_AXIS_GAP
	case Property::ColumnGap: style.column_gap = value; return true;
#endif
#if GEA_CSS_PERCENT_GAP
	case Property::RowGapPercent: style.row_gap_percent = value; return true;
	case Property::ColumnGapPercent: style.column_gap_percent = value; return true;
#endif
#if GEA_CSS_MARGIN_AUTO
	case Property::MarginTopAuto: style.margin_auto = (style.margin_auto & ~1) | (value ? 1 : 0); return true;
#endif
#if GEA_CSS_MARGIN_AUTO
	case Property::MarginRightAuto: style.margin_auto = (style.margin_auto & ~2) | (value ? 2 : 0); return true;
#endif
#if GEA_CSS_MARGIN_AUTO
	case Property::MarginBottomAuto: style.margin_auto = (style.margin_auto & ~4) | (value ? 4 : 0); return true;
#endif
#if GEA_CSS_MARGIN_AUTO
	case Property::MarginLeftAuto: style.margin_auto = (style.margin_auto & ~8) | (value ? 8 : 0); return true;
#endif
#if GEA_CSS_BOX_EXPRESSIONS
	case Property::MarginTopExpression: rstyleMut(style).margin_expression[0] = value; return true;
#endif
#if GEA_CSS_BOX_EXPRESSIONS
	case Property::MarginRightExpression: rstyleMut(style).margin_expression[1] = value; return true;
#endif
#if GEA_CSS_BOX_EXPRESSIONS
	case Property::MarginBottomExpression: rstyleMut(style).margin_expression[2] = value; return true;
#endif
#if GEA_CSS_BOX_EXPRESSIONS
	case Property::MarginLeftExpression: rstyleMut(style).margin_expression[3] = value; return true;
#endif
#if GEA_CSS_BOX_EXPRESSIONS
	case Property::PaddingTopExpression: rstyleMut(style).padding_expression[0] = value; return true;
#endif
#if GEA_CSS_BOX_EXPRESSIONS
	case Property::PaddingRightExpression: rstyleMut(style).padding_expression[1] = value; return true;
#endif
#if GEA_CSS_BOX_EXPRESSIONS
	case Property::PaddingBottomExpression: rstyleMut(style).padding_expression[2] = value; return true;
#endif
#if GEA_CSS_BOX_EXPRESSIONS
	case Property::PaddingLeftExpression: rstyleMut(style).padding_expression[3] = value; return true;
#endif
#if GEA_CSS_WIDTH_EXPRESSIONS
	case Property::WidthExpression:
		style.width_expression = value;
		style.width = kUnset;
#if GEA_CSS_WIDTH_PERCENT
		style.width_percent = kUnset;
#endif
		return true;
#endif
#if GEA_CSS_HEIGHT_EXPRESSIONS
	case Property::HeightExpression:
		style.height_expression = value;
		style.height = kUnset;
#if GEA_CSS_HEIGHT_PERCENT
		style.height_percent = kUnset;
#endif
		return true;
#endif
#if GEA_CSS_ORDER
	case Property::Order: style.order = value; return true;
#endif
#if GEA_CSS_GAP
	case Property::Gap:
		style.gap = value;
#if GEA_CSS_AXIS_GAP
	style.row_gap = style.column_gap = kUnset;
#endif
#if GEA_CSS_PERCENT_GAP
		style.row_gap_percent = style.column_gap_percent = kUnset;
#endif
		return true;
#endif
	case Property::Width:
#if GEA_CSS_WIDTH_EXPRESSIONS
		style.width_expression = -1;
#endif
		style.width = value;
#if GEA_CSS_WIDTH_PERCENT
		style.width_percent = kUnset;
#endif
		return true;
	case Property::Height:
#if GEA_CSS_HEIGHT_EXPRESSIONS
		style.height_expression = -1;
#endif
		style.height = value;
#if GEA_CSS_HEIGHT_PERCENT
		style.height_percent = kUnset;
#endif
		return true;
	case Property::WidthPercent:
#if GEA_CSS_WIDTH_EXPRESSIONS
		style.width_expression = -1;
#endif
#if GEA_CSS_WIDTH_PERCENT
		style.width_percent = value;
#endif
		style.width = kUnset;
		return true;
	case Property::HeightPercent:
#if GEA_CSS_HEIGHT_EXPRESSIONS
		style.height_expression = -1;
#endif
#if GEA_CSS_HEIGHT_PERCENT
		style.height_percent = value;
#endif
		style.height = kUnset;
		return true;
#if GEA_CSS_MIN_WIDTH
	case Property::MinWidth: style.min_width = value; return true;
#endif
#if GEA_CSS_MIN_HEIGHT
	case Property::MinHeight: style.min_height = value; return true;
#endif
#if GEA_CSS_MAX_WIDTH
	case Property::MaxWidth: style.max_width = value; return true;
#endif
#if GEA_CSS_MAX_HEIGHT
	case Property::MaxHeight: style.max_height = value; return true;
#endif
#if GEA_CSS_FLEX_FACTORS
	case Property::Flex: style.flex = value; return true;
	case Property::FlexShrink: style.flex_shrink = value; return true;
#endif
	case Property::FlexBasis:
#if GEA_CSS_FLEX_BASIS_EXPRESSIONS
		if (rstyle(style).flex_basis_expression >= 0) rstyleMut(style).flex_basis_expression = -1;
#endif
#if GEA_CSS_FLEX_BASIS
		style.flex_basis = value;
#endif
		return true;
#if GEA_CSS_FLEX_BASIS_EXPRESSIONS
	case Property::FlexBasisExpression:
		rstyleMut(style).flex_basis_expression = value;
#if GEA_CSS_FLEX_BASIS
		style.flex_basis = kUnset;
#endif
		return true;
#endif
#if GEA_CSS_PADDING
	case Property::PaddingTop:
#if GEA_CSS_BOX_EXPRESSIONS
		if (rstyle(style).padding_expression[0] >= 0) rstyleMut(style).padding_expression[0] = -1;
#endif
		style.padding[0] = value; return true;
	case Property::PaddingRight:
#if GEA_CSS_BOX_EXPRESSIONS
		if (rstyle(style).padding_expression[1] >= 0) rstyleMut(style).padding_expression[1] = -1;
#endif
		style.padding[1] = value; return true;
	case Property::PaddingBottom:
#if GEA_CSS_BOX_EXPRESSIONS
		if (rstyle(style).padding_expression[2] >= 0) rstyleMut(style).padding_expression[2] = -1;
#endif
		style.padding[2] = value; return true;
	case Property::PaddingLeft:
#if GEA_CSS_BOX_EXPRESSIONS
		if (rstyle(style).padding_expression[3] >= 0) rstyleMut(style).padding_expression[3] = -1;
#endif
		style.padding[3] = value; return true;
#endif
#if GEA_CSS_MARGINS
	case Property::MarginTop:
#if GEA_CSS_BOX_EXPRESSIONS
		if (rstyle(style).margin_expression[0] >= 0) rstyleMut(style).margin_expression[0] = -1;
#endif

#if GEA_CSS_MARGIN_AUTO
		style.margin_auto &= ~1;
#endif
		 style.margin[0] = value; return true;
	case Property::MarginRight:
#if GEA_CSS_BOX_EXPRESSIONS
		if (rstyle(style).margin_expression[1] >= 0) rstyleMut(style).margin_expression[1] = -1;
#endif

#if GEA_CSS_MARGIN_AUTO
		style.margin_auto &= ~2;
#endif
		 style.margin[1] = value; return true;
	case Property::MarginBottom:
#if GEA_CSS_BOX_EXPRESSIONS
		if (rstyle(style).margin_expression[2] >= 0) rstyleMut(style).margin_expression[2] = -1;
#endif

#if GEA_CSS_MARGIN_AUTO
		style.margin_auto &= ~4;
#endif
		 style.margin[2] = value; return true;
	case Property::MarginLeft:
#if GEA_CSS_BOX_EXPRESSIONS
		if (rstyle(style).margin_expression[3] >= 0) rstyleMut(style).margin_expression[3] = -1;
#endif

#if GEA_CSS_MARGIN_AUTO
		style.margin_auto &= ~8;
#endif
		 style.margin[3] = value; return true;
#endif
	case Property::Position: if (value == kPositionFixed) treeState().fixedPositionUsed = true; style.position = value; return true;
	case Property::Top:
#if GEA_CSS_POSITION_TOP
		GEA_CSS_POSITION_PX_0(style) = encodePositionPx(value);
#if GEA_CSS_POSITION_TOP_PERCENT
		GEA_CSS_POSITION_PERCENT_0(style) = kUnset;
#endif
		return true;
#else
		return false;
#endif
	case Property::Right:
#if GEA_CSS_POSITION_RIGHT
		GEA_CSS_POSITION_PX_1(style) = encodePositionPx(value);
#if GEA_CSS_POSITION_RIGHT_PERCENT
		GEA_CSS_POSITION_PERCENT_1(style) = kUnset;
#endif
		return true;
#else
		return false;
#endif
	case Property::Bottom:
#if GEA_CSS_POSITION_BOTTOM
		GEA_CSS_POSITION_PX_2(style) = encodePositionPx(value);
#if GEA_CSS_POSITION_BOTTOM_PERCENT
		GEA_CSS_POSITION_PERCENT_2(style) = kUnset;
#endif
		return true;
#else
		return false;
#endif
	case Property::Left:
#if GEA_CSS_POSITION_LEFT
		GEA_CSS_POSITION_PX_3(style) = encodePositionPx(value);
#if GEA_CSS_POSITION_LEFT_PERCENT
		GEA_CSS_POSITION_PERCENT_3(style) = kUnset;
#endif
		return true;
#else
		return false;
#endif
	case Property::TopPercent:
#if GEA_CSS_POSITION_TOP_PERCENT
		GEA_CSS_POSITION_PERCENT_0(style) = value;
#if GEA_CSS_POSITION_TOP
		GEA_CSS_POSITION_PX_0(style) = kUnset;
#endif
		return true;
#else
		return false;
#endif
	case Property::RightPercent:
#if GEA_CSS_POSITION_RIGHT_PERCENT
		GEA_CSS_POSITION_PERCENT_1(style) = value;
#if GEA_CSS_POSITION_RIGHT
		GEA_CSS_POSITION_PX_1(style) = kUnset;
#endif
		return true;
#else
		return false;
#endif
	case Property::BottomPercent:
#if GEA_CSS_POSITION_BOTTOM_PERCENT
		GEA_CSS_POSITION_PERCENT_2(style) = value;
#if GEA_CSS_POSITION_BOTTOM
		GEA_CSS_POSITION_PX_2(style) = kUnset;
#endif
		return true;
#else
		return false;
#endif
	case Property::LeftPercent:
#if GEA_CSS_POSITION_LEFT_PERCENT
		GEA_CSS_POSITION_PERCENT_3(style) = value;
#if GEA_CSS_POSITION_LEFT
		GEA_CSS_POSITION_PX_3(style) = kUnset;
#endif
		return true;
#else
		return false;
#endif
#if GEA_CSS_Z_INDEX
	case Property::ZIndex:
		style.z_index_auto = value == kZIndexAuto;
		style.z_index = style.z_index_auto ? 0 : std::clamp(value, -32768, 32767);
		return true;
#endif
	case Property::BackgroundColor: {
		style.bg_color = StyleValues::pixelFromStyleValue(value);
		style.bg_alpha = 255;
		return true;
	}
	case Property::BackgroundAlpha: style.bg_alpha = static_cast<std::uint8_t>(std::clamp(value, 0, 255)); return true;
	case Property::BackgroundImage:
		StyleValues::applyBackgroundImage(style, value, static_cast<int>(&target - treeState().nodes));
		return true;
	case Property::HasBackground: style.has_bg = value; return true;
#if GEA_CSS_ACTIVE_BACKGROUND
	case Property::ActiveBackgroundColor:
		style.active_bg_color = StyleValues::pixelFromStyleValue(value);
		return true;
#endif
#if GEA_CSS_ACTIVE_BACKGROUND
	case Property::HasActiveBackground: style.has_active_bg = value; return true;
#endif
	case Property::Color:
		style.text_color = StyleValues::pixelFromStyleValue(value);
#if GEA_CSS_TEXT_ALPHA
		style.text_alpha = 255;
#endif
		return true;
#if GEA_CSS_OPACITY
	case Property::Opacity:
		style.opacity = static_cast<std::uint8_t>(value < 0 ? 0 : value > 255 ? 255 : value);
		return true;
#endif
	case Property::ColorAlpha:
#if GEA_CSS_TEXT_ALPHA
		style.text_alpha = static_cast<std::uint8_t>(std::clamp(value, 0, 255));
#endif
		return true;
	case Property::BorderAlpha:
#if GEA_CSS_BORDER_ALPHA
		style.border_alpha = static_cast<std::uint8_t>(std::clamp(value, 0, 255));
#endif
		return true;
#if GEA_CSS_SIDE_BORDERS
	case Property::BorderTopAlpha:
	case Property::BorderRightAlpha:
	case Property::BorderBottomAlpha:
	case Property::BorderLeftAlpha:
		rstyleMut(style).border_side_alpha[static_cast<int>(property) - static_cast<int>(Property::BorderTopAlpha)] = static_cast<std::uint8_t>(std::clamp(value, 0, 255));
		return true;
#endif
	case Property::BorderColorCurrent: setBorderColorBinding(style, -1, value != 0); return true;
#if GEA_CSS_SIDE_BORDERS
	case Property::BorderTopColorCurrent:
	case Property::BorderRightColorCurrent:
	case Property::BorderBottomColorCurrent:
	case Property::BorderLeftColorCurrent:
		setBorderColorBinding(style, static_cast<int>(property) - static_cast<int>(Property::BorderTopColorCurrent), value != 0);
		return true;
#endif
	case Property::BorderWidth:
		setComputedBorderWidth(style, -1, value, target.parent >= 0 ? &treeState().nodes[target.parent].computedStyle() : nullptr); return true;
#if GEA_CSS_BORDER_COLORS
	case Property::BorderColor:
		setBorderColorBinding(style, -1, false);
		style.border_color = StyleValues::pixelFromStyleValue(value);
#if GEA_CSS_BORDER_ALPHA
		style.border_alpha = 255;
#endif
		return true;
#endif
	// border-style: whether the side draws at all (none is the initial value),
	// then, where the build has them, the relief/dash codes (none stores 0).
	case Property::BorderTopRelief:
	case Property::BorderRightRelief:
	case Property::BorderBottomRelief:
	case Property::BorderLeftRelief: {
		const int side = static_cast<int>(property) - static_cast<int>(Property::BorderTopRelief);
		setBorderSideStyle(style, side, value != kBorderStyleNone);
#if GEA_CSS_BORDER_RELIEF
		const uint8_t relief = value == kBorderStyleNone ? 0 : static_cast<uint8_t>(value);
		if (rstyle(style).border_relief[side] != relief) rstyleMut(style).border_relief[side] = relief;
#endif
		return true;
	}
	case Property::BorderRelief: {
		setBorderSideStyle(style, -1, value != kBorderStyleNone);
#if GEA_CSS_BORDER_RELIEF
		const uint8_t relief = value == kBorderStyleNone ? 0 : static_cast<uint8_t>(value);
		if (relief == 0 && !hasBorderRelief(style)) return true;
		for (int side = 0; side < 4; ++side) rstyleMut(style).border_relief[side] = relief;
#endif
		return true;
	}
#if GEA_CSS_SIDE_BORDERS
	case Property::BorderTopWidth: setComputedBorderWidth(style, 0, value, target.parent >= 0 ? &treeState().nodes[target.parent].computedStyle() : nullptr); return true;
	case Property::BorderRightWidth: setComputedBorderWidth(style, 1, value, target.parent >= 0 ? &treeState().nodes[target.parent].computedStyle() : nullptr); return true;
	case Property::BorderBottomWidth: setComputedBorderWidth(style, 2, value, target.parent >= 0 ? &treeState().nodes[target.parent].computedStyle() : nullptr); return true;
	case Property::BorderLeftWidth: setComputedBorderWidth(style, 3, value, target.parent >= 0 ? &treeState().nodes[target.parent].computedStyle() : nullptr); return true;
	case Property::BorderTopColor:
		setBorderColorBinding(style, 0, false);
		rstyleMut(style).border_side_color[0] = StyleValues::pixelFromStyleValue(value);
		rstyleMut(style).border_side_alpha[0] = 255;
		return true;
	case Property::BorderRightColor:
		setBorderColorBinding(style, 1, false);
		rstyleMut(style).border_side_color[1] = StyleValues::pixelFromStyleValue(value);
		rstyleMut(style).border_side_alpha[1] = 255;
		return true;
	case Property::BorderBottomColor:
		setBorderColorBinding(style, 2, false);
		rstyleMut(style).border_side_color[2] = StyleValues::pixelFromStyleValue(value);
		rstyleMut(style).border_side_alpha[2] = 255;
		return true;
	case Property::BorderLeftColor:
		setBorderColorBinding(style, 3, false);
		rstyleMut(style).border_side_color[3] = StyleValues::pixelFromStyleValue(value);
		rstyleMut(style).border_side_alpha[3] = 255;
		return true;
#endif
	case Property::BorderRadiusTopLeft:
		style.border_radius[GEA_CSS_RADIUS_INDEX(0)] = value;
#if GEA_CSS_PERCENT_RADIUS
		style.border_radius_percent[GEA_CSS_RADIUS_INDEX(0)] = kUnset;
#endif
		return true;
	case Property::BorderRadiusTopRight:
		style.border_radius[GEA_CSS_RADIUS_INDEX(1)] = value;
#if GEA_CSS_PERCENT_RADIUS
		style.border_radius_percent[GEA_CSS_RADIUS_INDEX(1)] = kUnset;
#endif
		return true;
	case Property::BorderRadiusBottomRight:
		style.border_radius[GEA_CSS_RADIUS_INDEX(2)] = value;
#if GEA_CSS_PERCENT_RADIUS
		style.border_radius_percent[GEA_CSS_RADIUS_INDEX(2)] = kUnset;
#endif
		return true;
	case Property::BorderRadiusBottomLeft:
		style.border_radius[GEA_CSS_RADIUS_INDEX(3)] = value;
#if GEA_CSS_PERCENT_RADIUS
		style.border_radius_percent[GEA_CSS_RADIUS_INDEX(3)] = kUnset;
#endif
		return true;
#if GEA_CSS_PERCENT_RADIUS
	case Property::BorderRadiusTopLeftPercent:
		style.border_radius_percent[GEA_CSS_RADIUS_INDEX(0)] = value;
		style.border_radius[GEA_CSS_RADIUS_INDEX(0)] = 0;
		return true;
	case Property::BorderRadiusTopRightPercent:
		style.border_radius_percent[GEA_CSS_RADIUS_INDEX(1)] = value;
		style.border_radius[GEA_CSS_RADIUS_INDEX(1)] = 0;
		return true;
	case Property::BorderRadiusBottomRightPercent:
		style.border_radius_percent[GEA_CSS_RADIUS_INDEX(2)] = value;
		style.border_radius[GEA_CSS_RADIUS_INDEX(2)] = 0;
		return true;
	case Property::BorderRadiusBottomLeftPercent:
		style.border_radius_percent[GEA_CSS_RADIUS_INDEX(3)] = value;
		style.border_radius[GEA_CSS_RADIUS_INDEX(3)] = 0;
		return true;
#endif
	case Property::FontId: style.font_id = value; return true;
	case Property::FontSize: style.font_size = value; return true;
#if GEA_CSS_FONT_WEIGHT
	case Property::FontWeight: style.font_weight = value; return true;
#endif
#if GEA_CSS_FONT_STRETCH
	case Property::FontStretch: style.font_stretch = value; return true;
#endif
#if GEA_CSS_LINE_HEIGHT
	case Property::LineHeight:
#if GEA_CSS_LINE_HEIGHT_MULTIPLIER
		if (style.line_height_multiplier >= 0) style.line_height_multiplier = -1;
#endif
#if GEA_CSS_LINE_HEIGHT_EXPRESSIONS
		if (rstyle(style).line_height_expression >= 0) rstyleMut(style).line_height_expression = -1;
#endif
		style.line_height = value; return true;
#if GEA_CSS_LINE_HEIGHT_EXPRESSIONS
	case Property::LineHeightExpression:
#if GEA_CSS_LINE_HEIGHT_MULTIPLIER
		if (style.line_height_multiplier >= 0) style.line_height_multiplier = -1;
#endif
		rstyleMut(style).line_height_expression = value;
		style.line_height = resolveLineHeightExpression(static_cast<int>(&target - treeState().nodes), value); return true;
#endif
#if GEA_CSS_LINE_HEIGHT_MULTIPLIER
	case Property::LineHeightMultiplier:
		style.line_height_multiplier = value;
#if GEA_CSS_LINE_HEIGHT_EXPRESSIONS
		if (rstyle(style).line_height_expression >= 0) rstyleMut(style).line_height_expression = -1;
#endif
		style.line_height = resolveLineHeightMultiplier(static_cast<int>(&target - treeState().nodes), value); return true;
#endif
#endif
#if GEA_CSS_TEXT_ALIGN
	case Property::TextAlign: style.text_align = value; return true;
#endif
	case Property::TextAlignLast: style.text_align_last = value; return true;
	case Property::TextWrapStyle: style.text_wrap_style = static_cast<std::int8_t>(value); return true;
#if GEA_CSS_TEXT_EMPHASIS
	case Property::TextEmphasisStyle: style.text_emphasis = static_cast<uint8_t>((style.text_emphasis & ~0x0f) | (value & 0x0f)); return true;
	case Property::TextEmphasisPosition: style.text_emphasis = static_cast<uint8_t>((style.text_emphasis & ~0x10) | (value & 0x10)); return true;
	case Property::TextEmphasisColorMode: style.text_emphasis = static_cast<uint8_t>((style.text_emphasis & ~0x60) | (value & 0x60)); return true;
	case Property::TextEmphasisColor: style.text_emphasis_color = StyleValues::pixelFromStyleValue(value); return true;
#endif
#if GEA_CSS_TEXT_FILL_COLOR
	case Property::TextFillMode: style.text_fill_set = static_cast<uint8_t>(value); return true;
	case Property::TextFillColor: style.text_fill_color = StyleValues::pixelFromStyleValue(value); return true;
	case Property::TextFillAlpha: style.text_fill_alpha = static_cast<uint8_t>(value); return true;
#endif
	case Property::VerticalAlign: style.vertical_align = value; return true;
#if GEA_CSS_TEXT_DECORATION
	case Property::TextDecoration: style.text_decoration = value; return true;
#endif
#if GEA_CSS_TEXT_TRANSFORM
	case Property::TextTransform: style.text_transform = value; return true;
#endif
#if GEA_CSS_LETTER_SPACING
	case Property::LetterSpacing: style.letter_spacing = static_cast<std::int16_t>(value); return true;
#endif
#if GEA_CSS_WHITE_SPACE
	case Property::WhiteSpace: style.white_space = static_cast<std::int8_t>(value); return true;
#endif
#if GEA_CSS_TEXT_OVERFLOW
	case Property::TextOverflow: style.text_overflow = static_cast<std::int8_t>(value); return true;
#endif
#if GEA_CSS_TRANSFORMS
	case Property::TransformStyle: rstyleMut(style).transform_preserve_3d = value != 0; return true;
#endif
#if GEA_CSS_VISIBILITY
	case Property::Visibility: style.visibility = static_cast<std::int8_t>(value); return true;
#endif
#if GEA_CSS_TRANSFORMS
	case Property::Backface: style.backface_hidden = static_cast<std::int8_t>(value); return true;
#endif
#if GEA_CSS_POINTER_EVENTS
	case Property::PointerEvents: style.pointer_events = static_cast<std::int8_t>(value); return true;
#endif
#if GEA_CSS_OVERFLOW_AXES
	case Property::Overflow: {
		const auto next = static_cast<std::int8_t>(value);
		style.overflow = next;
		style.overflow_x = next;
		style.overflow_y = next;
		return true;
	}
	case Property::OverflowX: {
		const auto next = static_cast<std::int8_t>(value);
		style.overflow_x = next;
		style.overflow = aggregateOverflow(next, style.overflow_y);
		return true;
	}
	case Property::OverflowY: {
		const auto next = static_cast<std::int8_t>(value);
		style.overflow_y = next;
		style.overflow = aggregateOverflow(style.overflow_x, next);
		return true;
	}
#else
	case Property::Overflow:
	case Property::OverflowX:
	case Property::OverflowY:
		style.overflow = static_cast<std::int8_t>(value); return true;
#endif
#if GEA_CSS_MASK
	case Property::MaskRightFadeWidth:
		style.mask_right_fade_width = static_cast<std::int16_t>(value < 0 ? 0 : value > 32767 ? 32767 : value);
		return true;
#endif
#if GEA_UI_IMAGE_NODES
	case Property::ImageId:
		if (target.image_id != value) {
			auto &images = gea::framework::graphics::ImageStore::instance();
			images.retain(value);
			images.release(target.image_id);
			target.image_id = value;
		}
		return true;
#endif
#if GEA_CSS_IMAGE_FIT
	case Property::ImageFit: style.image_fit = value; return true;
#endif
#if GEA_CSS_TRANSFORMS
	case Property::TransformTranslateOuterAxes: rstyleMut(style).transform_translate_outer_axes = value; return true;
	case Property::RotateAngle: rstyleMut(style).rotate_angle = value; return true;
	case Property::RotateAxisX: rstyleMut(style).rotate_axis_x = value; return true;
	case Property::RotateAxisY: rstyleMut(style).rotate_axis_y = value; return true;
	case Property::RotateAxisZ: rstyleMut(style).rotate_axis_z = value; return true;
	case Property::ScaleX: rstyleMut(style).scale_x = value; return true;
	case Property::ScaleY: rstyleMut(style).scale_y = value; return true;
	case Property::ScaleZ: rstyleMut(style).scale_z = value; return true;
	case Property::TranslatePresent: rstyleMut(style).translate_present = value != 0; return true;
	case Property::TranslateX: rstyleMut(style).translate_x = value; return true;
	case Property::TranslateY: rstyleMut(style).translate_y = value; return true;
	case Property::TranslateZ: rstyleMut(style).translate_z = value; return true;
	case Property::TranslateXPercent: rstyleMut(style).translate_x_percent = value; return true;
	case Property::TranslateYPercent: rstyleMut(style).translate_y_percent = value; return true;
	case Property::TransformPresent: rstyleMut(style).transform_present = value != 0; return true;
	case Property::RotatePresent: rstyleMut(style).rotate_present = value != 0; return true;
	case Property::ScalePresent: rstyleMut(style).scale_present = value != 0; return true;
#endif
#if GEA_CSS_FILTERS
	case Property::FilterPresent: rstyleMut(style).filter_present = value != 0; return true;
#endif
#if GEA_CSS_TRANSFORMS
	case Property::TransformRotate: rstyleMut(style).transform_rotate = value; return true;
	case Property::TransformRotateX: rstyleMut(style).transform_rotate_x = value; return true;
	case Property::TransformRotateY: rstyleMut(style).transform_rotate_y = value; return true;
	case Property::TransformTranslateX: rstyleMut(style).transform_translate_x = value; return true;
	case Property::TransformTranslateY: rstyleMut(style).transform_translate_y = value; return true;
	case Property::TransformTranslateZ: rstyleMut(style).transform_translate_z = value; return true;
	case Property::TransformTranslateXPercent: rstyleMut(style).transform_translate_x_percent = value; return true;
	case Property::TransformTranslateYPercent: rstyleMut(style).transform_translate_y_percent = value; return true;
	case Property::TransformScaleX: rstyleMut(style).transform_scale_x = value; return true;
	case Property::TransformScaleY: rstyleMut(style).transform_scale_y = value; return true;
	case Property::TransformScaleZ: rstyleMut(style).transform_scale_z = value; return true;
	case Property::TransformOriginX: rstyleMut(style).transform_origin_x = value; return true;
	case Property::TransformOriginY: rstyleMut(style).transform_origin_y = value; return true;
	case Property::Perspective: rstyleMut(style).perspective = value; return true;
	case Property::PerspectiveOriginX: rstyleMut(style).perspective_origin_x = value; return true;
	case Property::PerspectiveOriginY: rstyleMut(style).perspective_origin_y = value; return true;
#endif
#if GEA_CSS_FILTERS
	case Property::FilterBlur: rstyleMut(style).filter_blur_radius = value; return true;
#endif
#if GEA_CSS_BOX_SHADOW
	case Property::BoxShadowInset:
		rstyleMut(style).box_shadow_inset = value != 0 ? 1 : 0;
		return true;
#endif
#if GEA_CSS_BOX_SHADOW
	case Property::BoxShadowOffsetX: rstyleMut(style).box_shadow_offset_x = value; return true;
#endif
#if GEA_CSS_BOX_SHADOW
	case Property::BoxShadowOffsetY: rstyleMut(style).box_shadow_offset_y = value; return true;
#endif
#if GEA_CSS_BOX_SHADOW
	case Property::BoxShadowBlur: rstyleMut(style).box_shadow_blur_radius = value; return true;
#endif
#if GEA_CSS_BOX_SHADOW
	case Property::BoxShadowSpread: rstyleMut(style).box_shadow_spread = value; return true;
#endif
#if GEA_CSS_BOX_SHADOW
	case Property::BoxShadowColor:
		rstyleMut(style).box_shadow_color = StyleValues::pixelFromStyleValue(value);
		return true;
#endif
#if GEA_CSS_BOX_SHADOW
	case Property::BoxShadowAlpha:
		rstyleMut(style).box_shadow_alpha = static_cast<std::uint8_t>(value < 0 ? 0 : value > 255 ? 255 : value);
		return true;
#endif
	default:
		return false;
	}
}

bool setClassRuleValueFast(NodeHandle node, Property property, int value)
{
	if (!node) return true;
	auto &state = treeState();
	if (state.styleInvalidationSuppressionDepth <= 0) return false;
	const int nodeId = node.id();
	if (nodeId < 0 || nodeId >= state.nodeCount) return true;
	Node &target = state.nodes[nodeId];
	return setClassRuleValueFastUnchecked(target, property, value);
}

void setStyleValue(const NodeHandle &node, Property property, int value, StyleApplicationSource source)
{
	// One validity check; a Style would copy the owner only to check it again.
	const int id = node.id();
	if (id < 0) return;
	setValidatedStyleValue(node, id, property, value, source);
}

// setStyleValue for a caller that has already resolved `node`'s live `id`.
void setValidatedStyleValue(const NodeHandle &node, int id, Property property, int value, StyleApplicationSource source)
{
	if (source == StyleApplicationSource::ClassRule) {
		if (id == g_resolvedFontNode && isFontMetricProperty(property)) return;
		if (id == g_resolvedLineHeightNode && isLineHeightProperty(property)) return;
		if (setClassRuleValueFast(node, property, value)) return;
		Tree::instance().setStyleFromClass(id, property, value);
	} else {
		setInlineStyleValue(id, property, value);
	}
}

void setLengthStyleValue(NodeHandle node, const CssLengthSpec &length, Property property, int value, StyleApplicationSource source)
{
	setStyleValue(node, property, value, source);
	if (source == StyleApplicationSource::Inline && length.unit == CssLengthUnit::Px && std::isfinite(length.value))
		ensureRareData(node.id()).inlineStyles.setCssPixels(property, length.value);
}

void setLengthStyleValue(NodeHandle node, const std::string &text, Property property, int value, StyleApplicationSource source)
{
	CssLengthSpec length;
	if (parseCompiledLengthSpec(text, length)) setLengthStyleValue(node, length, property, value, source);
	else setStyleValue(node, property, value, source);
}

void setStyleValueKnownTarget(NodeHandle node,
                              Node &target,
                              Property property,
                              int value,
                              StyleApplicationSource source)
{
	if (source == StyleApplicationSource::ClassRule &&
	    treeState().styleInvalidationSuppressionDepth > 0 &&
	    setClassRuleValueFastUnchecked(target, property, value))
		return;
	setStyleValue(node, property, value, source);
}

void setPositionOffsetValue(NodeHandle node,
                            Property lengthProperty,
                            Property percentProperty,
                            const std::string &value,
                            LengthAxis axis,
                            StyleApplicationSource source)
{
	if (toLowerAscii(trimCssValue(value)) == "auto") {
		setStyleValue(node, lengthProperty, kUnset, source);
		return;
	}
	int percent = 0;
	if (parseSimplePercentPermille(value, percent)) {
		setStyleValue(node, percentProperty, percent, source);
		return;
	}
	// parseSimplePercentPermille only recognises a BARE `NN%`. An inline
	// `left: calc(50% - 1.2%)` fell through to parseLengthForNode, which froze it to px
	// against percentBasisForNode() -- the VIEWPORT, because JSX styles a child before
	// its parent element exists -- and nothing ever re-resolved it after the append.
	if (const CssLengthSpec *compiled = cachedCompiledCssLengthSpec(value)) {
		const ResolvedCssLength resolved = resolveCompiledLengthForNodeDetailed(*compiled, node.id(), axis);
		if (resolved.isPercent) {
			setStyleValue(node, percentProperty, roundToInt(resolved.value), source);
			return;
		}
	}
	setLengthStyleValue(node, value, lengthProperty, parseLengthForNode(value, node.id(), axis), source);
}

int deferredLengthExpression(const CssLengthSpec &length)
{
	CssLengthSpec expression = length;
	if (expression.unit != CssLengthUnit::Expression) {
		auto &cache = boxLengthExpressionCache();
		int handle = -1;
		for (const auto &entry : cache)
			if (entry.first.unit == length.unit && entry.first.value == length.value) { handle = entry.second; break; }
		if (handle < 0) {
			CssLengthExpression wrapper;
			wrapper.a = length;
			wrapper.b = CssLengthSpec{0, CssLengthUnit::Px};
			if (!storeCompiledCssLengthExpressionSpec(wrapper, expression)) return -1;
			handle = static_cast<int>(expression.value);
			cache.push_back({length, handle});
		}
		expression = CssLengthSpec{static_cast<float>(handle), CssLengthUnit::Expression};
	}
	return static_cast<int>(expression.value);
}

void setFlexBasisValue(NodeHandle node, bool hasBasis, const CssLengthSpec &length, StyleApplicationSource source)
{
	if (hasBasis && (length.unit == CssLengthUnit::Expression || lengthNeedsLayout(length, node.id()))) {
		const int expression = deferredLengthExpression(length);
		if (expression >= 0) setStyleValue(node, Property::FlexBasisExpression, expression, source);
	} else {
		if (hasBasis) setLengthStyleValue(node, length, Property::FlexBasis, resolveCompiledLengthForNode(length, node.id(), LengthAxis::Horizontal), source);
		else setStyleValue(node, Property::FlexBasis, kUnset, source);
	}
}

void setBoxLengthValue(NodeHandle node, bool padding, int side, const CssLengthSpec &length, StyleApplicationSource source)
{
	const Property pixel = static_cast<Property>(static_cast<int>(padding ? Property::PaddingTop : Property::MarginTop) + side);
	const int value = length.unit == CssLengthUnit::Auto ? 0 : resolveCompiledLengthForNode(length, node.id(), LengthAxis::Horizontal);
	setLengthStyleValue(node, length, pixel, padding ? std::max(0, value) : value, source);
	if (!padding)
		setStyleValue(node, static_cast<Property>(static_cast<int>(Property::MarginTopAuto) + side), length.unit == CssLengthUnit::Auto, source);
	// A var() can acquire a percentage or font-relative value later, even
	// when its current fallback is a constant. Keep that expression too.
	if (length.unit != CssLengthUnit::Expression && !lengthNeedsLayout(length, node.id())) return;
	const int expression = deferredLengthExpression(length);
	if (expression < 0) return;
	setStyleValue(node, static_cast<Property>(static_cast<int>(padding ? Property::PaddingTopExpression : Property::MarginTopExpression) + side),
	              expression, source);
}

void setGapLengthValues(NodeHandle node, CssDeclarationId declaration, const CssLengthSpec &row, const CssLengthSpec &column, StyleApplicationSource source)
{
	if (declaration == CssDeclarationId::Gap)
		setLengthStyleValue(node, row, Property::Gap, row.unit == CssLengthUnit::Percent ? 0 : resolveCompiledLengthForNode(row, node.id(), LengthAxis::Vertical), source);
	for (int axis = 0; axis < 2; ++axis) {
		if (declaration == CssDeclarationId::RowGap && axis != 0) continue;
		if (declaration == CssDeclarationId::ColumnGap && axis != 1) continue;
		const auto &length = axis == 0 ? row : column;
		const bool percent = length.unit == CssLengthUnit::Percent;
		setLengthStyleValue(node, length, axis == 0 ? Property::RowGap : Property::ColumnGap,
		                    percent ? 0 : resolveCompiledLengthForNode(length, node.id(), axis == 0 ? LengthAxis::Vertical : LengthAxis::Horizontal), source);
		setStyleValue(node, axis == 0 ? Property::RowGapPercent : Property::ColumnGapPercent,
		              percent ? roundToInt(length.value * 10.0) : kUnset, source);
	}
}

void setSizeValue(NodeHandle node,
                  Property lengthProperty,
                  Property percentProperty,
                  const std::string &value,
                  LengthAxis axis,
                  StyleApplicationSource source)
{
	const std::string keyword = toLowerAscii(trimCssValue(value));
	if ((lengthProperty == Property::Width || lengthProperty == Property::Height) &&
	    (keyword == "min-content" || keyword == "max-content" || keyword == "fit-content" || keyword == "stretch")) {
		setStyleValue(node, lengthProperty == Property::Width ? Property::WidthExpression : Property::HeightExpression,
		              keyword == "min-content" ? kSizeMinContent : keyword == "max-content" ? kSizeMaxContent :
		              keyword == "fit-content" ? kSizeFitContent : kSizeStretch,
		              source);
		return;
	}
	CssLengthSpec spec;
	if (parseCompiledLengthSpec(value, spec, true) && spec.unit == CssLengthUnit::Expression &&
	    lengthNeedsLayout(spec, node.id()) &&
	    !resolveCompiledLengthForNodeDetailed(spec, node.id(), axis).isPercent) {
		setStyleValue(node, lengthProperty == Property::Width ? Property::WidthExpression : Property::HeightExpression,
		              static_cast<int>(spec.value), source);
		return;
	}
	// `width: auto` / `height: auto` is the CSS initial value: size the box to its
	// content (the same as not declaring width/height at all). Map it to kUnset on
	// BOTH the length and percent companions so the flex pass autosizes the box.
	// Without this, parseLengthForNode("auto") falls through to its 0 keyword
	// fallback, so an explicit `width: auto` collapsed the box to a 0px width
	// (e.g. topbar buttons rendered 0-wide, overlapping their labels) — diverging
	// from the browser, which content-sizes it.
	if (toLowerAscii(trimCssValue(value)) == "auto") {
		setStyleValue(node, lengthProperty, kUnset, source);
		setStyleValue(node, percentProperty, kUnset, source);
		return;
	}
	int percent = 0;
	if (parseSimplePercentPermille(value, percent))
		setStyleValue(node, percentProperty, percent, source);
	else
		setLengthStyleValue(node, value, lengthProperty, parseLengthForNode(value, node.id(), axis), source);
}

void setAllPadding(NodeHandle node, int value, StyleApplicationSource source)
{
	setStyleValue(node, Property::PaddingTop, value, source);
	setStyleValue(node, Property::PaddingRight, value, source);
	setStyleValue(node, Property::PaddingBottom, value, source);
	setStyleValue(node, Property::PaddingLeft, value, source);
}

void setPaddingBox(NodeHandle node, const BoxLengths &box, StyleApplicationSource source)
{
	setStyleValue(node, Property::PaddingTop, box.top, source);
	setStyleValue(node, Property::PaddingRight, box.right, source);
	setStyleValue(node, Property::PaddingBottom, box.bottom, source);
	setStyleValue(node, Property::PaddingLeft, box.left, source);
}

void setAllMargin(NodeHandle node, int value, StyleApplicationSource source)
{
	setStyleValue(node, Property::MarginTop, value, source);
	setStyleValue(node, Property::MarginRight, value, source);
	setStyleValue(node, Property::MarginBottom, value, source);
	setStyleValue(node, Property::MarginLeft, value, source);
}

void setMarginBox(NodeHandle node, const BoxLengths &box, StyleApplicationSource source)
{
	setStyleValue(node, Property::MarginTop, box.top, source);
	setStyleValue(node, Property::MarginRight, box.right, source);
	setStyleValue(node, Property::MarginBottom, box.bottom, source);
	setStyleValue(node, Property::MarginLeft, box.left, source);
}

void setAllBorderRadius(NodeHandle node, int value, StyleApplicationSource source)
{
	setStyleValue(node, Property::BorderRadiusTopLeft, value, source);
#if GEA_CSS_CORNER_RADIUS
	setStyleValue(node, Property::BorderRadiusTopRight, value, source);
	setStyleValue(node, Property::BorderRadiusBottomRight, value, source);
	setStyleValue(node, Property::BorderRadiusBottomLeft, value, source);
#endif
}

Property borderRadiusLengthProperty(int corner)
{
	switch (corner) {
	case 0: return Property::BorderRadiusTopLeft;
	case 1: return Property::BorderRadiusTopRight;
	case 2: return Property::BorderRadiusBottomRight;
	default: return Property::BorderRadiusBottomLeft;
	}
}

Property borderRadiusPercentProperty(int corner)
{
	switch (corner) {
	case 0: return Property::BorderRadiusTopLeftPercent;
	case 1: return Property::BorderRadiusTopRightPercent;
	case 2: return Property::BorderRadiusBottomRightPercent;
	default: return Property::BorderRadiusBottomLeftPercent;
	}
}

void setBorderRadiusCornerValue(NodeHandle node,
                                int corner,
                                const std::string &value,
                                StyleApplicationSource source)
{
	int percent = 0;
	if (parseSimplePercentPermille(value, percent))
		setStyleValue(node, borderRadiusPercentProperty(corner), percent, source);
	else
		setLengthStyleValue(node, value, borderRadiusLengthProperty(corner), parseLengthForNode(value, node.id(), LengthAxis::None), source);
}

void applyBorderRadiusValue(NodeHandle node, const std::string &value, StyleApplicationSource source)
{
	if (!node) return;
	const auto axes = splitTopLevel(value, '/');
	const auto parts = splitWords(axes.empty() ? value : axes[0]);
	if (parts.empty()) return;
	const std::string &tl = parts[0];
	setBorderRadiusCornerValue(node, 0, tl, source);
#if GEA_CSS_CORNER_RADIUS
	const std::string &tr = parts.size() > 1 ? parts[1] : tl;
	const std::string &br = parts.size() > 2 ? parts[2] : tl;
	const std::string &bl = parts.size() > 3 ? parts[3] : tr;
	setBorderRadiusCornerValue(node, 1, tr, source);
	setBorderRadiusCornerValue(node, 2, br, source);
	setBorderRadiusCornerValue(node, 3, bl, source);
#endif
}

void setIndividualRotation(NodeHandle node, const IndividualRotation &r, bool present, StyleApplicationSource source)
{
	setStyleValue(node, Property::RotatePresent, present, source);
	setStyleValue(node, Property::RotateAngle, r.angle, source);
	setStyleValue(node, Property::RotateAxisX, r.x, source);
	setStyleValue(node, Property::RotateAxisY, r.y, source);
	setStyleValue(node, Property::RotateAxisZ, r.z, source);
}

void setIndividualScale(NodeHandle node, const int (&scale)[3], bool present, StyleApplicationSource source)
{
	setStyleValue(node, Property::ScalePresent, present, source);
	setStyleValue(node, Property::ScaleX, scale[0], source);
	setStyleValue(node, Property::ScaleY, scale[1], source);
	setStyleValue(node, Property::ScaleZ, scale[2], source);
}

void setIndividualTranslation(NodeHandle node, const TransformComponents &t, StyleApplicationSource source)
{
	setStyleValue(node, Property::TranslatePresent, t.hasTranslateX || t.hasTranslateY || t.hasTranslateZ, source);
	setStyleValue(node, Property::TranslateX, t.translateX, source);
	setStyleValue(node, Property::TranslateY, t.translateY, source);
	setStyleValue(node, Property::TranslateZ, t.translateZ, source);
	setStyleValue(node, Property::TranslateXPercent, t.translateXPercent, source);
	setStyleValue(node, Property::TranslateYPercent, t.translateYPercent, source);
}

// transform: inherit takes the parent's transform list as it computed.
TransformComponents inheritedTransformComponents(int nodeId)
{
	TransformComponents t;
	const int parent = Tree::instance().node(nodeId).parent;
	if (parent < 0) return t;
	const RareStyle &r = rstyle(Tree::instance().node(parent).computedStyle());
	t.translateOuterAxes = r.transform_translate_outer_axes;
	t.rotateX = r.transform_rotate_x; t.rotateY = r.transform_rotate_y; t.rotateZ = r.transform_rotate;
	t.translateX = r.transform_translate_x; t.translateY = r.transform_translate_y; t.translateZ = r.transform_translate_z;
	t.translateXPercent = r.transform_translate_x_percent; t.translateYPercent = r.transform_translate_y_percent;
	t.scaleX = r.transform_scale_x; t.scaleY = r.transform_scale_y; t.scaleZ = r.transform_scale_z;
	t.hasRotateZ = r.transform_present;
	return t;
}

void setTransformComponents(NodeHandle node, const TransformComponents &t, StyleApplicationSource source)
{
	setStyleValue(node, Property::TransformTranslateOuterAxes, t.translateOuterAxes, source);
	setStyleValue(node, Property::TransformPresent, t.hasRotateX || t.hasRotateY || t.hasRotateZ || t.hasTranslateX || t.hasTranslateY || t.hasTranslateZ || t.hasScaleX || t.hasScaleY || t.hasScaleZ, source);
	{
		static const bool gTraceCube = std::getenv("GEA_DEBUG_CUBE") != nullptr;
		if (gTraceCube)
			std::printf("[cube] setTransformComponents node=%d src=%d rx=%d ry=%d rz=%d tz=%d sx=%d sy=%d sz=%d\n",
			            node.id(), static_cast<int>(source), t.rotateX, t.rotateY, t.rotateZ, t.translateZ, t.scaleX,
			            t.scaleY, t.scaleZ);
	}
	setStyleValue(node, Property::TransformRotateX, t.rotateX, source);
	setStyleValue(node, Property::TransformRotateY, t.rotateY, source);
	setStyleValue(node, Property::TransformRotate, t.rotateZ, source);
	setStyleValue(node, Property::TransformTranslateX, t.translateX, source);
	setStyleValue(node, Property::TransformTranslateY, t.translateY, source);
	setStyleValue(node, Property::TransformTranslateZ, t.translateZ, source);
	setStyleValue(node, Property::TransformTranslateXPercent, t.translateXPercent, source);
	setStyleValue(node, Property::TransformTranslateYPercent, t.translateYPercent, source);
	setStyleValue(node, Property::TransformScaleX, t.scaleX, source);
	setStyleValue(node, Property::TransformScaleY, t.scaleY, source);
	setStyleValue(node, Property::TransformScaleZ, t.scaleZ, source);
}

bool applyTransformComponentsFast(NodeHandle node, const TransformComponents &t, StyleApplicationSource source)
{
#if GEA_CSS_TRANSFORMS
	setStyleValue(node, Property::TransformTranslateOuterAxes, t.translateOuterAxes, source);
	setStyleValue(node, Property::TransformPresent, t.hasRotateX || t.hasRotateY || t.hasRotateZ || t.hasTranslateX || t.hasTranslateY || t.hasTranslateZ || t.hasScaleX || t.hasScaleY || t.hasScaleZ, source);
	{
		static const bool gTraceCube = std::getenv("GEA_DEBUG_CUBE") != nullptr;
		if (gTraceCube)
			std::printf("[cube] applyTransformComponentsFast node=%d src=%d rx=%d ry=%d rz=%d tz=%d sx=%d sy=%d sz=%d\n",
			            node.id(), static_cast<int>(source), t.rotateX, t.rotateY, t.rotateZ, t.translateZ, t.scaleX,
			            t.scaleY, t.scaleZ);
	}
	if (!node) return true;
	if (source != StyleApplicationSource::ClassRule) return false;
	auto &state = treeState();
	const int nodeId = node.id();
	if (nodeId < 0 || nodeId >= state.nodeCount) return true;
	Node &target = state.nodes[nodeId];
	const RareStyle &current = rstyle(target.computedStyle());
	if (current.transform_rotate_x == static_cast<int16_t>(t.rotateX) &&
	    current.transform_rotate_y == static_cast<int16_t>(t.rotateY) &&
	    current.transform_rotate == static_cast<int16_t>(t.rotateZ) &&
	    current.transform_translate_x == static_cast<int16_t>(t.translateX) &&
	    current.transform_translate_y == static_cast<int16_t>(t.translateY) &&
	    current.transform_translate_z == static_cast<int16_t>(t.translateZ) &&
	    current.transform_translate_x_percent == static_cast<int16_t>(t.translateXPercent) &&
	    current.transform_translate_y_percent == static_cast<int16_t>(t.translateYPercent) &&
	    current.transform_scale_x == static_cast<int16_t>(t.scaleX) &&
	    current.transform_scale_y == static_cast<int16_t>(t.scaleY) &&
	    current.transform_scale_z == static_cast<int16_t>(t.scaleZ))
		return true;
	RareStyle &rs = rstyleMut(target.mutableStyle());
	rs.transform_rotate_x = static_cast<int16_t>(t.rotateX);
	rs.transform_rotate_y = static_cast<int16_t>(t.rotateY);
	rs.transform_rotate = static_cast<int16_t>(t.rotateZ);
	rs.transform_translate_x = static_cast<int16_t>(t.translateX);
	rs.transform_translate_y = static_cast<int16_t>(t.translateY);
	rs.transform_translate_z = static_cast<int16_t>(t.translateZ);
	rs.transform_translate_x_percent = static_cast<int16_t>(t.translateXPercent);
	rs.transform_translate_y_percent = static_cast<int16_t>(t.translateYPercent);
	rs.transform_scale_x = static_cast<int16_t>(t.scaleX);
	rs.transform_scale_y = static_cast<int16_t>(t.scaleY);
	rs.transform_scale_z = static_cast<int16_t>(t.scaleZ);
	{
		static const bool gTraceCube = std::getenv("GEA_DEBUG_CUBE") != nullptr;
		if (gTraceCube)
			std::printf("[cube]   stored node=%d suppress=%d mounted=%d\n", nodeId,
			            state.styleInvalidationSuppressionDepth,
			            nodeParticipatesInMountedTree(state, nodeId) ? 1 : 0);
	}
	if (state.styleInvalidationSuppressionDepth > 0) return true;
	if (!nodeParticipatesInMountedTree(state, nodeId)) return true;
	target.render.dirty = 1;
	if (state.fixedPositionUsed) target.render.layout_dirty = 1;
#if GEA_CSS_SCROLLING
	target.render.non_scroll_dirty = 1;
#endif
#if GEA_CSS_TRANSFORMS
	target.render.transform_dirty = 1;
#endif

#if GEA_CSS_TRANSFORMS
	state.transformScanSerial = ~0ull;
	state.transformScanValid = false;
#endif
	Tree::instance().markNodeDisplayCommandsDirty(nodeId);
	return true;
#else
	return false;
#endif
}

bool applyTransformSlotsFast(NodeHandle node, const std::int16_t *slots, StyleApplicationSource source)
{
#if GEA_CSS_TRANSFORMS
	{
		static const bool gTraceCube = std::getenv("GEA_DEBUG_CUBE") != nullptr;
		if (gTraceCube)
			std::printf("[cube] applyTransformSlotsFast node=%d src=%d rx=%d ry=%d rz=%d tz=%d sx=%d sy=%d\n", node.id(),
			            static_cast<int>(source), slots[0], slots[1], slots[2], slots[5], slots[8], slots[9]);
	}
	if (!node) return true;
	if (source != StyleApplicationSource::ClassRule) return false;
	auto &state = treeState();
	const int nodeId = node.id();
	if (nodeId < 0 || nodeId >= state.nodeCount) return true;
	Node &target = state.nodes[nodeId];
	const RareStyle &current = rstyle(target.computedStyle());
	if (current.transform_rotate_x == slots[0] &&
	    current.transform_rotate_y == slots[1] &&
	    current.transform_rotate == slots[2] &&
	    current.transform_translate_x == slots[3] &&
	    current.transform_translate_y == slots[4] &&
	    current.transform_translate_z == slots[5] &&
	    current.transform_translate_x_percent == slots[6] &&
	    current.transform_translate_y_percent == slots[7] &&
	    current.transform_scale_x == slots[8] &&
	    current.transform_scale_y == slots[9] &&
	    current.transform_scale_z == slots[10])
		return true;
	RareStyle &rs = rstyleMut(target.mutableStyle());
	rs.transform_rotate_x = slots[0];
	rs.transform_rotate_y = slots[1];
	rs.transform_rotate = slots[2];
	rs.transform_translate_x = slots[3];
	rs.transform_translate_y = slots[4];
	rs.transform_translate_z = slots[5];
	rs.transform_translate_x_percent = slots[6];
	rs.transform_translate_y_percent = slots[7];
	rs.transform_scale_x = slots[8];
	rs.transform_scale_y = slots[9];
	rs.transform_scale_z = slots[10];
	if (state.styleInvalidationSuppressionDepth > 0) return true;
	if (!nodeParticipatesInMountedTree(state, nodeId)) return true;
	target.render.dirty = 1;
	if (state.fixedPositionUsed) target.render.layout_dirty = 1;
#if GEA_CSS_SCROLLING
	target.render.non_scroll_dirty = 1;
#endif
#if GEA_CSS_TRANSFORMS
	target.render.transform_dirty = 1;
#endif

#if GEA_CSS_TRANSFORMS
	state.transformScanSerial = ~0ull;
	state.transformScanValid = false;
#endif
	Tree::instance().markNodeDisplayCommandsDirty(nodeId);
	return true;
#else
	return false;
#endif
}

Property borderSideWidthProperty(int side);

void setUniformBorderWidth(NodeHandle node, int width, StyleApplicationSource source)
{
	setStyleValue(node, Property::BorderWidth, width, source);
}

bool applyBorderWidthBox(NodeHandle node, const CssCompiledValue &compiled, StyleApplicationSource source)
{
	int widths[4];
	for (int side = 0; side < 4; ++side) {
		widths[side] = resolveBorderWidth(compiled.lengths[side], node.id());
		if (widths[side] < 0) return true;
	}
	bool uniform = widths[0] == widths[1] && widths[0] == widths[2] && widths[0] == widths[3];
	if (source == StyleApplicationSource::Inline)
		for (int side = 1; side < 4; ++side)
			uniform = uniform && compiled.lengths[side].unit == compiled.lengths[0].unit && compiled.lengths[side].value == compiled.lengths[0].value;
	setUniformBorderWidth(node, uniform ? widths[0] : 0, source);
	if (uniform && source == StyleApplicationSource::Inline && compiled.lengths[0].unit == CssLengthUnit::Px)
		ensureRareData(node.id()).inlineStyles.setCssPixels(Property::BorderWidth, compiled.lengths[0].value);
	if (!uniform)
		for (int side = 0; side < 4; ++side) setLengthStyleValue(node, compiled.lengths[side], borderSideWidthProperty(side), widths[side], source);
	return true;
}

Property borderSideColorProperty(int side);

// border: inherit takes the parent's computed style, width and colour per
// side; a currentColor border inherits the parent's colour, not this node's.
void applyInheritedBorder(NodeHandle node, StyleApplicationSource source)
{
	const int parent = Tree::instance().node(node.id()).parent;
	if (parent < 0) return;
	const ComputedStyle &from = Tree::instance().node(parent).computedStyle();
	for (int side = 0; side < 4; ++side)
		setStyleValue(node, static_cast<Property>(static_cast<int>(Property::BorderTopRelief) + side), rstyle(from).border_relief[side], source);
	setStyleValue(node, Property::BorderWidth, kInheritedBorderWidth, source);
	auto styleValue = [](style_color_t native, std::uint8_t alpha) {
		ParsedCssColor color;
		int a = 0;
		gea::framework::graphics::pixel::unpackNative8(native, &color.r, &color.g, &color.b, &a);
		color.a = alpha;
		color.valid = true;
		return static_cast<int>(cssColorStyleValue(color));
	};
	setStyleValue(node, Property::BorderColor, styleValue(borderPaintColor(from, 0), borderPaintAlpha(from, 0)), source);
#if GEA_CSS_BORDER_ALPHA
	setStyleValue(node, Property::BorderAlpha, borderPaintAlpha(from, 0), source);
#endif
#if GEA_CSS_SIDE_BORDERS
	for (int side = 0; side < 4; ++side) {
		setStyleValue(node, borderSideColorProperty(side), styleValue(borderPaintColor(from, side), borderPaintAlpha(from, side)), source);
		setStyleValue(node, static_cast<Property>(static_cast<int>(Property::BorderTopAlpha) + side), borderPaintAlpha(from, side), source);
	}
#endif
	markNodeDisplayCommandsDirtyForStyleApply(node.id());
}

void applyBorderShorthand(NodeHandle node, const std::string &value, StyleApplicationSource source)
{
	if (toLowerAscii(trimCssValue(value)) == "inherit") return applyInheritedBorder(node, source);
	CssCompiledValue compiled;
	if (!compileBorderShorthandValue(value, compiled)) return;
	const auto parts = splitFunctionAwareWords(value);
	const int width = resolveBorderWidth(compiled.lengths[0], node.id());
	if (width < 0) return;
	setLengthStyleValue(node, compiled.lengths[0], Property::BorderWidth, width, source);
	for (int side = 0; side < 4; ++side)
		setStyleValue(node, static_cast<Property>(static_cast<int>(Property::BorderTopRelief) + side), compiled.values[2], source);
	for (const auto &part : parts) {
		if (part.empty()) continue;
		if (parseCssColor(part).valid) {
			const ParsedCssColor color = parseCssColor(part);
			setStyleValue(node, Property::BorderColor, color.valid ? cssColorStyleValue(color) : parseColorStyleValue(value), source);
			if (color.valid) {
#if GEA_CSS_BORDER_ALPHA
				setStyleValue(node, Property::BorderAlpha, color.a, source);
#endif
				markNodeDisplayCommandsDirtyForStyleApply(node.id());
			}
			return;
		}
	}
	setStyleValue(node, Property::BorderColorCurrent, 1, source);
}

Property borderSideWidthProperty(int side)
{
	switch (side) {
	case 0: return Property::BorderTopWidth;
	case 1: return Property::BorderRightWidth;
	case 2: return Property::BorderBottomWidth;
	default: return Property::BorderLeftWidth;
	}
}

Property borderSideColorProperty(int side)
{
	switch (side) {
	case 0: return Property::BorderTopColor;
	case 1: return Property::BorderRightColor;
	case 2: return Property::BorderBottomColor;
	default: return Property::BorderLeftColor;
	}
}

int borderSideForProperty(const std::string &property, const char *suffix = "")
{
	const std::string tail = suffix ? suffix : "";
	if (property == std::string("border-top") + tail) return 0;
	if (property == std::string("border-right") + tail) return 1;
	if (property == std::string("border-bottom") + tail) return 2;
	if (property == std::string("border-left") + tail) return 3;
	return -1;
}

void applyBorderSideColorValue(NodeHandle node, int side, const std::string &value, StyleApplicationSource source)
{
	if (!node || side < 0 || side > 3) return;
	if (toLowerAscii(trimCssValue(value)) == "currentcolor") {
		setStyleValue(node, static_cast<Property>(static_cast<int>(Property::BorderTopColorCurrent) + side), 1, source);
		return;
	}
	const ParsedCssColor color = parseCssColor(firstColorToken(value));
	setStyleValue(node, borderSideColorProperty(side), color.valid ? cssColorStyleValue(color) : parseColorStyleValue(value), source);
	setStyleValue(node, static_cast<Property>(static_cast<int>(Property::BorderTopAlpha) + side), color.valid ? color.a : 255, source);
	markNodeDisplayCommandsDirtyForStyleApply(node.id());
}

void applyBorderSideShorthand(NodeHandle node, int side, const std::string &value, StyleApplicationSource source)
{
	if (!node || side < 0 || side > 3) return;
	CssCompiledValue compiled;
	if (!compileBorderShorthandValue(value, compiled)) return;
	const auto parts = splitFunctionAwareWords(value);
	const int width = resolveBorderWidth(compiled.lengths[0], node.id());
	if (width < 0) return;
	setLengthStyleValue(node, compiled.lengths[0], borderSideWidthProperty(side), width, source);
	setStyleValue(node, static_cast<Property>(static_cast<int>(Property::BorderTopRelief) + side), compiled.values[2], source);
	for (const auto &part : parts) {
		if (part.empty()) continue;
		if (parseCssColor(part).valid) {
			applyBorderSideColorValue(node, side, part, source);
			return;
		}
	}
	setStyleValue(node, static_cast<Property>(static_cast<int>(Property::BorderTopColorCurrent) + side), 1, source);
}

void applyBackgroundValue(NodeHandle node, const std::string &value, StyleApplicationSource source, bool shorthand = true)
{
	if (!node) return;
	CssCompiledValue compiled;
	compiled.declaration = shorthand ? CssDeclarationId::Background : CssDeclarationId::BackgroundImage;
	if (compileBackgroundValue(value, compiled)) {
		applyBackgroundHandle(node, compiled.values[0], shorthand, source);
		return;
	}
	CssCompiledBackground background;
	const ParsedCssColor color = backgroundBaseColor(value);
	if (!shorthand && color.valid) return;
	if (color.valid) { background.colorStyle = cssColorStyleValue(color); background.colorAlpha = color.a; }
	const auto layers = splitTopLevel(value, ',');
	if (layers.empty() || layers.size() > 65535) return;
	background.layerCount = layers.size();
	if (shorthand) {
		const int clip = compileBackgroundClip(value, true);
		if (clip < 0) return;
		background.clip = clip;
		if (!compileShorthandPlacement(layers, background)) return;
	}
#if GEA_CSS_BACKGROUND_IMAGES
	std::vector<StyleValues::BackgroundImageLayer> images;
#endif
	for (std::size_t layerIndex = 0; layerIndex < layers.size(); ++layerIndex) {
		const auto &layer = layers[layerIndex];
#if GEA_CSS_BACKGROUND_IMAGES
		if (const int image = backgroundUrlImage(layer); image >= -1) {
			images.push_back({static_cast<std::uint16_t>(layerIndex), static_cast<std::int16_t>(image)});
			continue;
		}
#endif
		const auto line = parseGradientLineLayer(layer, node.id());
		if (line.valid) {
			background.gridAxes |= line.vertical ? 1 : 2;
			background.gridColor = cssColorNative(line.color);
			background.gridAlpha = line.color.a;
			CssLengthSpec &length = line.vertical ? background.gridLineX : background.gridLineY;
			length.unit = CssLengthUnit::Px;
			length.value = line.lineWidth;
			if (line.vertical) background.hasGridLineX = 1; else background.hasGridLineY = 1;
			continue;
		}
		const auto gradient = parseLinearGradient(layer);
		if (gradient.valid) {
			if (background.hasGradient) { background.overlayLayer = background.gradientLayer; background.overlayGradient = background.gradient; background.hasOverlayGradient = 1; }
			background.gradientLayer = layerIndex;
			background.gradient = compileLinearGradientLayer(gradient);
			background.hasGradient = 1;
			continue;
		}
		const auto radial = parseRadialGradient(layer);
		if (radial.valid) { background.radialLayer = layerIndex; background.radialGradient = compileRadialGradientLayer(radial); background.hasRadialGradient = 1; }
	}
#if GEA_CSS_BACKGROUND_IMAGES
	if (!images.empty()) background.imageList = storeBackgroundImageList(images);
#endif
	if (!color.valid && !background.hasGradient && !background.hasRadialGradient && !background.gridAxes && !hasBackgroundImageList(background)) return;
	const auto handle = storeCompiledCssBackground(background);
	if (handle != kNoCompiledCssBackground) applyBackgroundHandle(node, handle, shorthand, source);
}

void applyBackgroundSizeValue(NodeHandle node, const std::string &value)
{
	if (!node) return;
	Node &target = treeState().nodes[node.id()];
	if (rstyle(target.computedStyle()).bg_grid_axes == 0) return;
	const auto layers = splitTopLevel(value, ',');
	if (layers.empty()) return;
	const auto parts = splitWords(layers[0]);
	if (parts.empty()) return;
	const int stepX = parseLengthForNode(parts[0], node.id(), LengthAxis::Horizontal);
	const int stepY = parseLengthForNode(parts.size() > 1 ? parts[1] : parts[0], node.id(), LengthAxis::Vertical);
#if GEA_EMBEDDED_RENDERER_LINEAR_GRADIENTS || GEA_EMBEDDED_RENDERER_RADIAL_GRADIENTS
	if (stepX > 0) rstyleMut(target.mutableStyle()).bg_grid_step_x = static_cast<uint16_t>(std::min(stepX, 65535));
	if (stepY > 0) rstyleMut(target.mutableStyle()).bg_grid_step_y = static_cast<uint16_t>(std::min(stepY, 65535));
#endif
	markNodeDisplayCommandsDirtyForStyleApply(node.id());
}

void applyTextColorValue(NodeHandle node, const std::string &value, StyleApplicationSource source)
{
	if (!node) return;
	const ParsedCssColor color = parseCssColor(firstColorToken(value));
	setStyleValue(node, Property::Color, color.valid ? cssColorStyleValue(color) : parseColorStyleValue(value), source);
#if GEA_CSS_TEXT_ALPHA
	setStyleValue(node, Property::ColorAlpha, color.valid ? color.a : 255, source);
#endif
	markNodeDisplayCommandsDirtyForStyleApply(node.id());
}

void applyBorderColorValue(NodeHandle node, const std::string &value, StyleApplicationSource source)
{
	if (!node) return;
	if (toLowerAscii(trimCssValue(value)) == "currentcolor") {
		setStyleValue(node, Property::BorderColorCurrent, 1, source);
		return;
	}
	const ParsedCssColor color = parseCssColor(firstColorToken(value));
	setStyleValue(node, Property::BorderColor, color.valid ? cssColorStyleValue(color) : parseColorStyleValue(value), source);
#if GEA_CSS_BORDER_ALPHA
	setStyleValue(node, Property::BorderAlpha, color.valid ? color.a : 255, source);
#endif
	markNodeDisplayCommandsDirtyForStyleApply(node.id());
}

int16_t *animatedTransformSlot(RareStyle &rs, Property property)
{
	switch (property) {
#if GEA_CSS_TRANSFORMS
	case Property::RotateAngle: return &rs.rotate_angle;
	case Property::ScaleX: return &rs.scale_x;
	case Property::ScaleY: return &rs.scale_y;
	case Property::ScaleZ: return &rs.scale_z;
	case Property::TranslateX: return &rs.translate_x;
	case Property::TranslateY: return &rs.translate_y;
	case Property::TranslateZ: return &rs.translate_z;
	case Property::TranslateXPercent: return &rs.translate_x_percent;
	case Property::TranslateYPercent: return &rs.translate_y_percent;
	case Property::TransformRotate: return &rs.transform_rotate;
	case Property::TransformRotateX: return &rs.transform_rotate_x;
	case Property::TransformRotateY: return &rs.transform_rotate_y;
	case Property::TransformTranslateX: return &rs.transform_translate_x;
	case Property::TransformTranslateY: return &rs.transform_translate_y;
	case Property::TransformTranslateZ: return &rs.transform_translate_z;
	case Property::TransformTranslateXPercent: return &rs.transform_translate_x_percent;
	case Property::TransformTranslateYPercent: return &rs.transform_translate_y_percent;
	case Property::TransformScaleX: return &rs.transform_scale_x;
	case Property::TransformScaleY: return &rs.transform_scale_y;
	case Property::TransformScaleZ: return &rs.transform_scale_z;
#endif
	default: return nullptr;
	}
}

bool applyAnimatedTransformStyleValueFast(int nodeId, Property property, int value)
{
	auto &state = treeState();
	if (nodeId < 0 || nodeId >= state.nodeCount) return true;
	Node &target = state.nodes[nodeId];
	RareStyle &rs = rstyleMut(target.mutableStyle());
	int16_t *slot = animatedTransformSlot(rs, property);
	if (!slot) return false;
	const int16_t next = static_cast<int16_t>(value);
	if (*slot == next) return true;
	*slot = next;
	if (state.styleInvalidationSuppressionDepth > 0) return true;
	if (!nodeParticipatesInMountedTree(state, nodeId)) return true;
	target.render.dirty = 1;
	if (state.fixedPositionUsed) target.render.layout_dirty = 1;
#if GEA_CSS_SCROLLING
	target.render.non_scroll_dirty = 1;
#endif
#if GEA_CSS_TRANSFORMS
	target.render.transform_dirty = 1;
#endif

#if GEA_CSS_TRANSFORMS
	state.transformScanSerial = ~0ull;
	state.transformScanValid = false;
#endif
	Tree::instance().markNodeDisplayCommandsDirty(nodeId);
	return true;
}

// Style::set for a node id its caller has validated.
void setInlineStyleValue(int nodeId, Property property, int value)
{
	if (nodeId < 0) return;
	#if GEA_CSS_ANIMATIONS
	double before = 0;
	const bool transition = inlineTransitionBefore(nodeId, property, before);
	#endif
	Tree::instance().setStyle(nodeId, property, value);
	#if GEA_CSS_ANIMATIONS
	if (transition) applyInlineTransition(nodeId, property, before);
	#endif
	// This element's cascaded lengths can depend on its own font too. Updating
	// descendants alone leaves, for example, class padding in ch at old metrics.
	if (isFontMetricProperty(property) || isLineHeightProperty(property)) recomputeSubtreeClassStyles(nodeId);
	else if (propertyAffectsDescendantStyle(property)) recomputeDescendantClassStyles(nodeId);
}

}  // namespace

StorageUsage styleDependencyStorageUsage()
{
    StorageUsage usage;
#if GEA_CSS_CUSTOM_PROPERTIES
    usage.staticBytes = sizeof(g_nodeRefs) + sizeof(g_nodeRefOverflow) + sizeof(g_recordingNode) + sizeof(g_customPropertyLookupCache);
    usage.addVector(g_nodeRefOverflow);
#elif !GEA_EMBEDDED_SHARED_STYLES
    usage.staticBytes = sizeof(g_nodeStyleTracked);
#endif
    return usage;
}

bool layoutSizeExpressionUsesPercentage(int nodeId, int expression)
{
	return expression >= 0 && lengthDependsOnInput(
	    CssLengthSpec{static_cast<float>(expression), CssLengthUnit::Expression}, nodeId, CssLengthUnit::Percent);
}

int resolveLayoutSizeExpression(int nodeId, int expression, bool horizontal)
{
	return resolveCompiledLengthForNode(CssLengthSpec{static_cast<float>(expression), CssLengthUnit::Expression},
	                                    nodeId, horizontal ? LengthAxis::Horizontal : LengthAxis::Vertical);
}

int resolveLineHeightMultiplier(int nodeId, int bits)
{
	float multiplier = 0;
	std::memcpy(&multiplier, &bits, sizeof(multiplier));
	return storedLineHeight(roundToInt(std::clamp(static_cast<double>(currentFontSizeForNode(nodeId)) * multiplier, 0.0, 32767.0)));
}

int resolveLineHeightExpression(int nodeId, int expression)
{
	LineHeightBasisScope scope(nodeId);
	return storedLineHeight(resolveLayoutSizeExpression(nodeId, expression, false));
}

int resolveLayoutFlexBasis(int nodeId, int percentageBasis, bool horizontal)
{
	const auto &style = treeState().nodes[nodeId].computedStyle();
	const int expression = rstyle(style).flex_basis_expression;
	if (expression < 0) return style.flex_basis;
	if (percentageBasis < 0 && layoutSizeExpressionUsesPercentage(nodeId, expression)) return kUnset;
	const int previous = g_boxPercentageBasis;
	g_boxPercentageBasis = std::max(0, percentageBasis);
	const int result = std::max(0, resolveLayoutSizeExpression(nodeId, expression, horizontal));
	g_boxPercentageBasis = previous;
	return result;
}

bool resolveLayoutBoxLengths(int nodeId, int percentageBasis)
{
#if GEA_CSS_BOX_EXPRESSIONS
	auto &node = treeState().nodes[nodeId];
#if !GEA_EMBEDDED_RARE_STYLE_INLINE
	if (node.computedStyle().rare_style < 0) return false;
#endif
	const RareStyle &rare = rstyle(node.computedStyle());
	const int previous = g_boxPercentageBasis;
	g_boxPercentageBasis = std::max(0, percentageBasis);
	bool changed = false;
	for (int side = 0; side < 4; ++side) {
		for (bool padding : {false, true}) {
			const int expression = padding ? rare.padding_expression[side] : rare.margin_expression[side];
			if (expression < 0) continue;
			const int raw = resolveLayoutSizeExpression(nodeId, expression, true);
			const int value = std::max(padding ? 0 : -32768, std::min(32767, raw));
			// Padding can have a proven unsigned byte range while margin remains
			// signed. Keep writes typed; the existing side choice already branches.
			if (padding) {
#if GEA_CSS_PADDING
				if (node.computedStyle().padding[side] != value) { node.mutableStyle().padding[side] = value; changed = true; }
#endif
			} else {
#if GEA_CSS_MARGINS
				if (node.computedStyle().margin[side] != value) { node.mutableStyle().margin[side] = static_cast<int16_t>(value); changed = true; }
#endif
			}
		}
	}
	g_boxPercentageBasis = previous;
	return changed;
#else
	(void)nodeId;
	(void)percentageBasis;
	return false;
#endif
}


void Style::set(Property property, int value) const
{
	setInlineStyleValue(nodeId(), property, value);
}

void Style::backgroundColor(int rgb565) const
{
	set(Property::BackgroundColor, rgb565);
	set(Property::HasBackground, 1);
}

void Style::setProperty(const std::string &property, const std::string &value) const
{
	if (nodeId() < 0) return;
	StyleSheet::instance().applyProperty(NodeHandle(nodeId_, identity_), property, value);
}

static std::string namedStyleDeclaration(const std::string &property)
{
	std::string name;
	if (property == "cssFloat") name = "float";
	else if (property.starts_with("--")) name = property;
	else {
		if (property.size() > 2 && property.starts_with("ms") && property[2] >= 'A' && property[2] <= 'Z')
			name.push_back('-');
		for (const char ch : property) {
			if (ch >= 'A' && ch <= 'Z') {
				name.push_back('-');
				name.push_back(static_cast<char>(ch + ('a' - 'A')));
			} else name.push_back(ch);
		}
	}
	if (name.find('\0') != std::string::npos || classifyDeclaration(name) == CssDeclarationId::Unknown) return {};
	return name;
}

bool Style::hasNamedProperty(const std::string &property) const
{
	return property == "setProperty" || property == "removeProperty" ||
	       (!property.starts_with("--") && !namedStyleDeclaration(property).empty());
}

bool Style::setNamedProperty(const std::string &property, const std::string &value) const
{
	const auto name = namedStyleDeclaration(property);
	if (name.empty()) return false;
	if (value.empty()) removeProperty(name);
	else setProperty(name, value);
	return true;
}

bool NodeHandle::setStyleNumberProperty(const std::string &property, double value) const
{
	// applyNumberDeclarationWithSource validates this handle; no Style, so no
	// second identity owner for the write.
	return StyleSheet::instance().applyNumberProperty(*this, property.c_str(), value);
}

bool Style::setNumberProperty(const std::string &property, double value) const
{
	if (nodeId() < 0) return false;
	// This Style holds the validated owner for the whole call, and numeric
	// style application keeps node ids, not handles, so the handle borrows it.
	return StyleSheet::instance().applyNumberProperty(NodeHandle(nodeId_, identity_, NodeHandle::Borrowed{}),
	                                                  property.c_str(), value);
}

bool Style::removeProperty(const std::string &property) const
{
	if (nodeId() < 0) return false;
	return StyleSheet::instance().removeProperty(NodeHandle(nodeId_, identity_), property);
}

void applyAnimatedStyleValue(int nodeId, Property property, int value)
{
	if (nodeId < 0) return;
	if (applyAnimatedTransformStyleValueFast(nodeId, property, value)) return;
	Tree::instance().setStyleFromClass(nodeId, property, value);
	if (propertyAffectsDescendantStyle(property)) recomputeDescendantClassStyles(nodeId);
}

namespace {

bool propertyAffectsDescendantStyle(Property property)
{
	return property == Property::Color || property == Property::ColorAlpha ||
	       property == Property::FontId ||
	       property == Property::FontSize ||
	       property == Property::FontWeight ||
	       property == Property::LineHeight || property == Property::LineHeightExpression || property == Property::LineHeightMultiplier ||
	       property == Property::TextAlign || property == Property::TextAlignLast || property == Property::TextWrapStyle ||
#if GEA_CSS_TEXT_EMPHASIS
	       property == Property::TextEmphasisStyle || property == Property::TextEmphasisPosition ||
	       property == Property::TextEmphasisColorMode || property == Property::TextEmphasisColor ||
#endif
#if GEA_CSS_TEXT_FILL_COLOR
	       property == Property::TextFillMode || property == Property::TextFillColor || property == Property::TextFillAlpha ||
#endif
	       property == Property::TextTransform ||
	       property == Property::LetterSpacing ||
	       property == Property::WhiteSpace || property == Property::Visibility || property == Property::BorderWidth ||
	       (property >= Property::BorderTopWidth && property <= Property::BorderLeftWidth);
}

void applyInheritedStyleDefaults(int node)
{
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return;
	const int parent = state.nodes[node].parent;
	if (parent < 0 || parent >= state.nodeCount) return;

	const auto &parentStyle = state.nodes[parent].computedStyle();
	auto &style = state.nodes[node].mutableStyle();
	style.text_color = parentStyle.text_color;
#if GEA_CSS_TEXT_ALPHA
	style.text_alpha = parentStyle.text_alpha;
#endif
#if GEA_CSS_FONT_STRETCH
	style.font_stretch = parentStyle.font_stretch;
#endif
	style.font_id = parentStyle.font_id;
	style.font_size = parentStyle.font_size;
#if GEA_CSS_FONT_WEIGHT
	style.font_weight = parentStyle.font_weight;
#endif
#if GEA_CSS_LINE_HEIGHT
	style.line_height = parentStyle.line_height;
#endif
#if GEA_CSS_LINE_HEIGHT_MULTIPLIER
	if (parentStyle.line_height_multiplier >= 0)
		style.line_height_multiplier = parentStyle.line_height_multiplier;
#endif
#if GEA_CSS_TEXT_ALIGN
	style.text_align = parentStyle.text_align;
#endif
	style.text_align_last = parentStyle.text_align_last;
	style.text_wrap_style = parentStyle.text_wrap_style;
#if GEA_CSS_TEXT_EMPHASIS
	style.text_emphasis = parentStyle.text_emphasis;
	style.text_emphasis_color = parentStyle.text_emphasis_color;
#endif
#if GEA_CSS_TEXT_FILL_COLOR
	style.text_fill_set = parentStyle.text_fill_set;
	style.text_fill_color = parentStyle.text_fill_color;
	style.text_fill_alpha = parentStyle.text_fill_alpha;
#endif
#if GEA_CSS_TEXT_TRANSFORM
	style.text_transform = parentStyle.text_transform;
#endif
#if GEA_CSS_LETTER_SPACING
	style.letter_spacing = parentStyle.letter_spacing;
#endif
#if GEA_CSS_WHITE_SPACE
	style.white_space = parentStyle.white_space;
#endif
#if GEA_CSS_VISIBILITY
	style.visibility = parentStyle.visibility;
#endif
}

bool applyNumberDeclarationWithSource(const NodeHandle &node,
                                      CssDeclarationId declaration,
                                      double value,
                                      StyleApplicationSource source)
{
	// The node is validated once here; its writes below reuse the live id.
	const int id = node.id();
	if (id < 0) return false;
	const int length = numericLength(value);
	switch (declaration) {
	case CssDeclarationId::Order:
		if (std::isfinite(value) && std::trunc(value) == value)
			setValidatedStyleValue(node, id, Property::Order, static_cast<int>(std::clamp(value, -2147483648.0, 2147483647.0)), source);
		return true;
	case CssDeclarationId::Gap:
		setValidatedStyleValue(node, id, Property::Gap, length, source);
		return true;
	case CssDeclarationId::Width:
		setValidatedStyleValue(node, id, Property::Width, length, source);
		return true;
	case CssDeclarationId::Height:
		setValidatedStyleValue(node, id, Property::Height, length, source);
		return true;
	case CssDeclarationId::MinWidth:
		setValidatedStyleValue(node, id, Property::MinWidth, length, source);
		return true;
	case CssDeclarationId::MinHeight:
		setValidatedStyleValue(node, id, Property::MinHeight, length, source);
		return true;
	case CssDeclarationId::MaxWidth:
		setValidatedStyleValue(node, id, Property::MaxWidth, length, source);
		return true;
	case CssDeclarationId::MaxHeight:
		setValidatedStyleValue(node, id, Property::MaxHeight, length, source);
		return true;
	case CssDeclarationId::Flex:
		setValidatedStyleValue(node, id, Property::Flex, rawNumber(value), source);
		setValidatedStyleValue(node, id, Property::FlexShrink, rawNumber(1.0), source);
		setValidatedStyleValue(node, id, Property::FlexBasis, kUnset, source);  // numeric `flex: N` has no explicit basis
		return true;
	case CssDeclarationId::Padding:
		setAllPadding(node, length, source);
		return true;
	case CssDeclarationId::PaddingTop:
		setValidatedStyleValue(node, id, Property::PaddingTop, length, source);
		return true;
	case CssDeclarationId::PaddingRight:
		setValidatedStyleValue(node, id, Property::PaddingRight, length, source);
		return true;
	case CssDeclarationId::PaddingBottom:
		setValidatedStyleValue(node, id, Property::PaddingBottom, length, source);
		return true;
	case CssDeclarationId::PaddingLeft:
		setValidatedStyleValue(node, id, Property::PaddingLeft, length, source);
		return true;
	case CssDeclarationId::Margin:
		setAllMargin(node, length, source);
		return true;
	case CssDeclarationId::MarginTop:
		setValidatedStyleValue(node, id, Property::MarginTop, length, source);
		return true;
	case CssDeclarationId::MarginRight:
		setValidatedStyleValue(node, id, Property::MarginRight, length, source);
		return true;
	case CssDeclarationId::MarginBottom:
		setValidatedStyleValue(node, id, Property::MarginBottom, length, source);
		return true;
	case CssDeclarationId::MarginLeft:
		setValidatedStyleValue(node, id, Property::MarginLeft, length, source);
		return true;
	case CssDeclarationId::Top:
		setValidatedStyleValue(node, id, Property::Top, length, source);
		return true;
	case CssDeclarationId::Right:
		setValidatedStyleValue(node, id, Property::Right, length, source);
		return true;
	case CssDeclarationId::Bottom:
		setValidatedStyleValue(node, id, Property::Bottom, length, source);
		return true;
	case CssDeclarationId::Left:
		setValidatedStyleValue(node, id, Property::Left, length, source);
		return true;
	case CssDeclarationId::ZIndex:
		setValidatedStyleValue(node, id, Property::ZIndex, rawNumber(value), source);
		return true;
	case CssDeclarationId::Opacity:
		setValidatedStyleValue(node, id, Property::Opacity, numericOpacity(value), source);
		return true;
	case CssDeclarationId::BorderWidth:
		if (value >= 0.0 && std::isfinite(value)) setUniformBorderWidth(node, snapBorderWidth(value), source);
		return true;
	case CssDeclarationId::BorderTopWidth:
		if (value >= 0.0 && std::isfinite(value)) setValidatedStyleValue(node, id, Property::BorderTopWidth, snapBorderWidth(value), source);
		return true;
	case CssDeclarationId::BorderRightWidth:
		if (value >= 0.0 && std::isfinite(value)) setValidatedStyleValue(node, id, Property::BorderRightWidth, snapBorderWidth(value), source);
		return true;
	case CssDeclarationId::BorderBottomWidth:
		if (value >= 0.0 && std::isfinite(value)) setValidatedStyleValue(node, id, Property::BorderBottomWidth, snapBorderWidth(value), source);
		return true;
	case CssDeclarationId::BorderLeftWidth:
		if (value >= 0.0 && std::isfinite(value)) setValidatedStyleValue(node, id, Property::BorderLeftWidth, snapBorderWidth(value), source);
		return true;
	case CssDeclarationId::BorderRadius:
		setAllBorderRadius(node, length, source);
		return true;
	case CssDeclarationId::BorderTopLeftRadius:
		setValidatedStyleValue(node, id, Property::BorderRadiusTopLeft, length, source);
		return true;
	case CssDeclarationId::BorderTopRightRadius:
		setValidatedStyleValue(node, id, Property::BorderRadiusTopRight, length, source);
		return true;
	case CssDeclarationId::BorderBottomRightRadius:
		setValidatedStyleValue(node, id, Property::BorderRadiusBottomRight, length, source);
		return true;
	case CssDeclarationId::BorderBottomLeftRadius:
		setValidatedStyleValue(node, id, Property::BorderRadiusBottomLeft, length, source);
		return true;
	case CssDeclarationId::FontSize:
		setValidatedStyleValue(node, id, Property::FontSize, length, source);
		return true;
	case CssDeclarationId::LetterSpacing:
		if (!std::isfinite(value)) return false;
		setValidatedStyleValue(node, id, Property::LetterSpacing,
		                       static_cast<int>(std::lround(std::clamp(value * 100.0, -32768.0, 32767.0))), source);
		return true;
#if GEA_CSS_FONT_STRETCH
	case CssDeclarationId::FontStretch:
		if (!std::isfinite(value) || value <= 0) return false;
		setValidatedStyleValue(node, id, Property::FontStretch, std::clamp(roundToInt(std::clamp(value, 0.1, 3276.7) * 10), 1, 32767), source);
		return true;
#endif
	case CssDeclarationId::FontWeight:
		setValidatedStyleValue(node, id, Property::FontWeight, std::clamp(roundToInt(value), 1, 1000), source);
		return true;
	case CssDeclarationId::LineHeight: {
		const float multiplier = static_cast<float>(value);
		if (!std::isfinite(multiplier) || multiplier < 0) return false;
		int bits = 0; if (multiplier != 0) std::memcpy(&bits, &multiplier, sizeof(bits));
		setValidatedStyleValue(node, id, Property::LineHeightMultiplier, bits, source);
		return true;
	}
#if GEA_CSS_TRANSFORMS
	case CssDeclarationId::Transform:
		setValidatedStyleValue(node, id, Property::TransformPresent, 1, source);
		setValidatedStyleValue(node, id, Property::TransformRotate, numericRotateTenths(value), source);
		return true;
	case CssDeclarationId::Rotate: {
		IndividualRotation rotation; rotation.angle = numericRotateTenths(value);
		setIndividualRotation(node, rotation, true, source); return true;
	}
	case CssDeclarationId::Scale: {
		const int factor = roundToInt(std::clamp(value * 1000, -32768.0, 32767.0));
		const int scale[3] = {factor, factor, 1000};
		setIndividualScale(node, scale, true, source); return true;
	}
#endif
	default:
		return false;
	}
}

bool applyNumberPropertyWithSource(const NodeHandle &node, const char *property, double value, StyleApplicationSource source)
{
	// applyNumberDeclarationWithSource validates the node first.
	if (!property) return false;
	return applyNumberDeclarationWithSource(node, classifyDeclaration(property), value, source);
}

bool applyRuntimeLineHeightValue(NodeHandle node, std::uint8_t kind, const CssLengthSpec &length, StyleApplicationSource source);
bool applyLetterSpacingValue(NodeHandle node, const std::string &value, StyleApplicationSource source);
void applyBorderStyleValue(NodeHandle node, int side, const std::string &value, StyleApplicationSource source);
void setAuthoredLineHeightValue(NodeHandle node, const std::string &value, StyleApplicationSource source)
{
	CssCompiledValue compiled;
	if (compileLineHeightValue(value, compiled)) applyRuntimeLineHeightValue(node, compiled.aux, compiled.lengths[0], source);
	else setStyleValue(node, Property::LineHeight, parseLineHeightForNode(value, node.id()), source);
}

bool applyKnownResolvedPropertyWithSource(NodeHandle node, CssDeclarationId declaration, const std::string &value, StyleApplicationSource source)
{
	if (!node) return true;
	const int nodeId = node.id();
	const auto placement = backgroundPlacementProperty(declaration);
	if (placement != Property::Count) {
		const int parent = Tree::instance().node(nodeId).parent;
		const int handle = toLowerAscii(trimCssValue(value)) == "inherit"
		    ? (parent >= 0 ? backgroundPlacementHandle(Tree::instance().node(parent).computedStyle(), placement) : -1)
		    : compileBackgroundPlacement(declaration, value);
		if (handle >= -1) setStyleValue(node, placement, handle, source);
		return true;
	}
	if (isBorderWidthDeclaration(declaration) && toLowerAscii(trimCssValue(value)) == "inherit") {
		const int side = declaration == CssDeclarationId::BorderWidth ? -1 : static_cast<int>(declaration) - static_cast<int>(CssDeclarationId::BorderTopWidth);
		setStyleValue(node, side < 0 ? Property::BorderWidth : borderSideWidthProperty(side), kInheritedBorderWidth, source);
		return true;
	}

	switch (declaration) {
#if !GEA_CSS_GRID
	case CssDeclarationId::GridRowStart:
	case CssDeclarationId::GridColumnStart:
	case CssDeclarationId::GridRowEnd:
	case CssDeclarationId::GridColumnEnd:
	case CssDeclarationId::GridRow:
	case CssDeclarationId::GridColumn:
	case CssDeclarationId::GridArea:
	case CssDeclarationId::Grid:
	case CssDeclarationId::GridTemplate:
	case CssDeclarationId::GridTemplateColumns:
	case CssDeclarationId::GridTemplateRows:
		return false;
#endif
#if !GEA_CSS_TRANSFORMS
	case CssDeclarationId::TransformStyle:
	case CssDeclarationId::Translate:
	case CssDeclarationId::Transform:
	case CssDeclarationId::Rotate:
	case CssDeclarationId::Scale:
	case CssDeclarationId::TransformOrigin:
	case CssDeclarationId::Perspective:
	case CssDeclarationId::PerspectiveOrigin:
		return false;
#endif
#if !GEA_CSS_FLOATS
	case CssDeclarationId::Float:
	case CssDeclarationId::Clear:
		return false;
#endif
#if !GEA_CSS_WRITING_MODE
	case CssDeclarationId::Direction:
	case CssDeclarationId::WritingMode:
		return false;
#endif
#if !GEA_CSS_FONT_STRETCH
	case CssDeclarationId::FontStretch:
		return false;
#endif

	case CssDeclarationId::BackgroundClip: {
		const int parent = Tree::instance().node(nodeId).parent;
		const int clip = toLowerAscii(trimCssValue(value)) == "inherit"
		    ? (parent >= 0 ? rstyle(Tree::instance().node(parent).computedStyle()).bg_clip : 0)
		    : compileBackgroundClip(value);
		if (clip >= 0) setStyleValue(node, Property::BackgroundClip, clip, source);
		return true;
	}
	case CssDeclarationId::BackgroundBlendMode: {
#if GEA_CSS_BACKGROUND_BLEND
		const int parent = Tree::instance().node(nodeId).parent;
		const int blend = toLowerAscii(trimCssValue(value)) == "inherit"
		    ? (parent >= 0 ? rstyle(Tree::instance().node(parent).computedStyle()).bg_blend : 0)
		    : compileBackgroundBlendMode(value);
		if (blend >= 0) setStyleValue(node, Property::BackgroundBlendMode, blend, source);
#endif
		return true;
	}
	case CssDeclarationId::Contain: {
		const int parent = Tree::instance().node(nodeId).parent;
		const int flags = toLowerAscii(trimCssValue(value)) == "inherit"
		    ? (parent >= 0 ? (GEA_CSS_CONTAINMENT ? rstyle(Tree::instance().node(parent).computedStyle()).containment : 0) : 0)
		    : containmentValue(value);
		if (flags >= 0) setStyleValue(node, Property::Containment, flags, source);
		return true;
	}
	case CssDeclarationId::AspectRatio: {
		std::string ratio = toLowerAscii(trimCssValue(value));
		bool natural = false;
		if (ratio == "auto" || ratio == "initial" || ratio == "unset") {
			setStyleValue(node, Property::AspectRatio, 0, source);
			return true;
		}
		if (ratio == "inherit") {
			const int parent = Tree::instance().node(nodeId).parent;
			setStyleValue(node, Property::AspectRatio, parent >= 0 ? (GEA_CSS_ASPECT_RATIO ? rstyle(Tree::instance().node(parent).computedStyle()).aspect_ratio : 0) : 0, source);
			return true;
		}
		const auto words = splitFunctionAwareWords(ratio);
		ratio.clear();
		for (std::size_t i = 0; i < words.size(); ++i) {
			if (words[i] == "auto") {
				if (natural || (i != 0 && i + 1 != words.size())) return true;
				natural = true;
			} else {
				if (!ratio.empty()) ratio += ' ';
				ratio += words[i];
			}
		}
		const auto slash = ratio.find('/');
		const std::string numerator = trimCssValue(ratio.substr(0, slash));
		const std::string denominator = slash == std::string::npos ? "1" : trimCssValue(ratio.substr(slash + 1));
		auto number = [](const std::string &text, double &out) {
			if (text.empty()) return false;
			if (text.find_first_not_of("0123456789+-.eE") != std::string::npos) return false;
			char *end = nullptr;
			out = std::strtod(text.c_str(), &end);
			return end == text.c_str() + text.size() && std::isfinite(out) && out >= 0;
		};
		double a, b;
		if (!number(numerator, a) || !number(denominator, b)) return true;
		float encoded = 0;
		if (a > 0 && b > 0) {
			encoded = static_cast<float>(std::max(1e-37, std::min(1e37, a / b)));
			if (natural) encoded = -encoded;
		}
		int bits = 0;
		static_assert(sizeof(bits) == sizeof(encoded));
		std::memcpy(&bits, &encoded, sizeof(bits));
		setStyleValue(node, Property::AspectRatio, bits, source);
		return true;
	}
	case CssDeclarationId::BoxSizing:
		if (value == "content-box") setStyleValue(node, Property::BoxSizing, 0, source);
		if (value == "border-box") setStyleValue(node, Property::BoxSizing, 1, source);
		return true;
#if GEA_CSS_FLOATS
	case CssDeclarationId::Float:
		if (value == "none") setStyleValue(node, Property::Float, 0, source);
		if (value == "left") setStyleValue(node, Property::Float, 1, source);
		if (value == "right") setStyleValue(node, Property::Float, 2, source);
		return true;
#endif
	case CssDeclarationId::LineClamp:
	case CssDeclarationId::WebkitLineClamp:
	case CssDeclarationId::MaxLines:
	case CssDeclarationId::Continue:
	case CssDeclarationId::BlockEllipsis:
	case CssDeclarationId::Columns:
	case CssDeclarationId::ColumnCount:
	case CssDeclarationId::ColumnWidth:
	case CssDeclarationId::ColumnFill:
	case CssDeclarationId::ColumnSpan:
	case CssDeclarationId::BreakBefore:
	case CssDeclarationId::BreakAfter:
	case CssDeclarationId::TextEmphasis:
	case CssDeclarationId::TextEmphasisStyleDeclaration:
	case CssDeclarationId::TextEmphasisColorDeclaration:
	case CssDeclarationId::TextEmphasisPositionDeclaration:
	case CssDeclarationId::WebkitTextFillColor:
	// The border-image ids are never classified without the family; the labels
	// stay so the switch covers the enum.
	case CssDeclarationId::BorderImage:
	case CssDeclarationId::BorderImageSourceDeclaration:
	case CssDeclarationId::BorderImageSliceDeclaration:
	case CssDeclarationId::BorderImageWidthDeclaration:
	case CssDeclarationId::BorderImageOutsetDeclaration:
	case CssDeclarationId::BorderImageRepeatDeclaration: {
		StaticStylePropertyValue writes[kDirectPropertyGroupCapacity];
		int count = lineClampWrites(declaration, value, writes);
		if (count < 0) count = multicolWrites(declaration, value, writes);
#if GEA_CSS_TEXT_EMPHASIS
		if (count < 0) count = textEmphasisWrites(declaration, value, writes);
#endif
#if GEA_CSS_TEXT_FILL_COLOR
		if (count < 0) count = textFillWrites(declaration, value, writes);
#endif
#if GEA_CSS_BORDER_IMAGE
		if (count < 0) count = borderImageWrites(declaration, value, writes);
#endif
		for (int i = 0; i < count; ++i) setStyleValue(node, writes[i].property, writes[i].value, source);
		return true;
	}
	case CssDeclarationId::MarginTrim: {
		const int parent = Tree::instance().node(nodeId).parent;
		const int flags = toLowerAscii(trimCssValue(value)) == "inherit"
		    ? (parent >= 0 ? (GEA_CSS_MARGIN_TRIM ? rstyle(Tree::instance().node(parent).computedStyle()).margin_trim : 0) : 0)
		    : marginTrimValue(value);
		if (flags >= 0) setStyleValue(node, Property::MarginTrim, flags, source);
		return true;
	}
#if GEA_CSS_FLOATS
	case CssDeclarationId::Clear:
		if (value == "none") setStyleValue(node, Property::Clear, 0, source);
		if (value == "left") setStyleValue(node, Property::Clear, 1, source);
		if (value == "right") setStyleValue(node, Property::Clear, 2, source);
		if (value == "both") setStyleValue(node, Property::Clear, 3, source);
		return true;
#endif
#if GEA_CSS_WRITING_MODE
	case CssDeclarationId::Direction:
		if (value == "ltr" || value == "initial") setStyleValue(node, Property::Direction, 0, source);
		if (value == "rtl") setStyleValue(node, Property::Direction, 1, source);
		if (value == "inherit" || value == "unset") setStyleValue(node, Property::Direction, -1, source);
		return true;
	case CssDeclarationId::WritingMode:
		if (value == "horizontal-tb") setStyleValue(node, Property::WritingMode, 0, source);
		if (value == "vertical-lr") setStyleValue(node, Property::WritingMode, 1, source);
		if (value == "vertical-rl") setStyleValue(node, Property::WritingMode, 2, source);
		if (value == "sideways-rl") setStyleValue(node, Property::WritingMode, 3, source);
		if (value == "sideways-lr") setStyleValue(node, Property::WritingMode, 4, source);
		if (value == "inherit") setStyleValue(node, Property::WritingMode, -1, source);
		return true;
#endif
	case CssDeclarationId::FlexFlow: {
		int direction = 1;
		bool hasDirection = false;
		std::string wrapWords;
		for (const auto &part : splitFunctionAwareWords(value)) {
			if (part == "row" || part == "column" || part == "row-reverse" || part == "column-reverse") {
				if (hasDirection) return true;
				direction = flexDirectionValue(part); hasDirection = true;
			} else if (part == "wrap" || part == "nowrap" || part == "wrap-reverse" || part == "balance") {
				if (!wrapWords.empty()) wrapWords += ' ';
				wrapWords += part;
			} else return true;
		}
		const int wrap = wrapWords.empty() ? 0 : flexWrapValue(wrapWords);
		if (wrap >= 0 && (hasDirection || !wrapWords.empty())) {
			setStyleValue(node, Property::FlexDirection, direction, source);
			setStyleValue(node, Property::FlexWrap, wrap, source);
		}
		return true;
	}
	case CssDeclarationId::Gap:
	case CssDeclarationId::RowGap:
	case CssDeclarationId::ColumnGap: {
		const auto parts = splitFunctionAwareWords(value);
		if (parts.empty() || parts.size() > (declaration == CssDeclarationId::Gap ? 2u : 1u)) return true;
		CssLengthSpec specs[2];
		for (std::size_t i = 0; i < parts.size(); ++i) {
			if (parts[i] == "normal") specs[i] = CssLengthSpec{0, CssLengthUnit::Px};
			else if (!parseCompiledLengthSpec(parts[i], specs[i]) || specs[i].value < 0) return true;
		}
		if (parts.size() == 1) specs[1] = specs[0];
		setGapLengthValues(node, declaration, specs[0], specs[1], source);
		return true;
	}
	case CssDeclarationId::Order: {
		int order = 0;
		if (parseOrder(value, order)) setStyleValue(node, Property::Order, order, source);
		return true;
	}
	case CssDeclarationId::Display:
		setStyleValue(node, Property::Display, displayValue(value), source);
		return true;
	case CssDeclarationId::FlexDirection:
		setStyleValue(node, Property::FlexDirection, flexDirectionValue(value), source);
		return true;
	case CssDeclarationId::FlexWrap:
		if (value == "inherit") {
			const int parent = Tree::instance().node(nodeId).parent;
			setStyleValue(node, Property::FlexWrap, parent >= 0 ? Tree::instance().node(parent).computedStyle().flex_wrap : 0, source);
		} else if (flexWrapValue(value) >= 0) setStyleValue(node, Property::FlexWrap, flexWrapValue(value), source);
		return true;
	case CssDeclarationId::FlexLineCount: {
		int count = 1;
		if (value == "initial" || value == "unset") setStyleValue(node, Property::FlexLineCount, 1, source);
		else if (value == "inherit") {
			const int parent = Tree::instance().node(nodeId).parent;
			setStyleValue(node, Property::FlexLineCount, parent >= 0 ? (GEA_CSS_FLEX_LINE_COUNT ? rstyle(Tree::instance().node(parent).computedStyle()).flex_line_count : 1) : 1, source);
		} else if (parseOrder(value, count) && count >= 1) setStyleValue(node, Property::FlexLineCount, count, source);
		return true;
	}
	case CssDeclarationId::JustifyContent:
		if (flexAlignValue(value) < 0) return true;
		setStyleValue(node, Property::JustifyContent, flexAlignValue(value), source);
		return true;
	case CssDeclarationId::AlignItems:
		if (selfAlignValue(value, false) < 0) return true;
		setStyleValue(node, Property::AlignItems, selfAlignValue(value, false), source);
		return true;
	case CssDeclarationId::JustifyItems:
		if (selfAlignValue(value, true) < 0) return true;
		setStyleValue(node, Property::JustifyItems, selfAlignValue(value, true), source);
		return true;
	case CssDeclarationId::AlignContent:
		if (flexAlignValue(value) < 0) return true;
		setStyleValue(node, Property::AlignContent, flexAlignValue(value), source);
		return true;
	case CssDeclarationId::JustifySelf:
		if (justifySelfValue(value) < -1) return true;
		setStyleValue(node, Property::JustifySelf, justifySelfValue(value), source);
		return true;
	case CssDeclarationId::AlignSelf:
		if (alignSelfValue(value) < -1) return true;
		setStyleValue(node, Property::AlignSelf, alignSelfValue(value), source);
		return true;
	case CssDeclarationId::PlaceItems:
	case CssDeclarationId::PlaceContent:
	case CssDeclarationId::PlaceSelf: {
		Property alignProperty, justifyProperty;
		alignmentShorthandProperties(declaration, alignProperty, justifyProperty);
		int align, justify;
		if (toLowerAscii(trimCssValue(value)) == "inherit") {
			const int parent = Tree::instance().node(nodeId).parent;
			if (parent < 0) {
				align = justify = declaration == CssDeclarationId::PlaceSelf ? -1 : 0;
			} else {
				const auto &inherited = Tree::instance().node(parent).computedStyle();
				align = declaration == CssDeclarationId::PlaceItems ? inherited.align_items : declaration == CssDeclarationId::PlaceContent ? inherited.align_content : inherited.align_self;
				justify = declaration == CssDeclarationId::PlaceItems ? inherited.justify_items : declaration == CssDeclarationId::PlaceContent ? inherited.justify_content : (GEA_CSS_JUSTIFY_SELF ? rstyle(inherited).justify_self : -1);
			}
		} else if (!parseAlignmentShorthand(declaration, value, align, justify)) return true;
		setStyleValue(node, alignProperty, align, source);
		setStyleValue(node, justifyProperty, justify, source);
		return true;
	}
#if GEA_CSS_GRID
	case CssDeclarationId::GridRowStart:
	case CssDeclarationId::GridColumnStart:
	case CssDeclarationId::GridRowEnd:
	case CssDeclarationId::GridColumnEnd:
	{
		int line;
		if (parseGridLine(value, line)) setStyleValue(node, static_cast<Property>(static_cast<int>(Property::GridRowStart) + static_cast<int>(declaration) - static_cast<int>(CssDeclarationId::GridRowStart)), line, source);
		return true;
	}
	case CssDeclarationId::GridRow:
	case CssDeclarationId::GridColumn:
	case CssDeclarationId::GridArea: {
		const auto parts = splitTopLevel(value, '/');
		const bool area = declaration == CssDeclarationId::GridArea;
		if (parts.empty() || parts.size() > (area ? 4u : 2u)) return true;
		int lines[4] = {};
		for (std::size_t i = 0; i < parts.size(); ++i) if (!parseGridLine(parts[i], lines[i])) return true;
		if (area) {
			for (int i = 0; i < 4; ++i) setStyleValue(node, static_cast<Property>(static_cast<int>(Property::GridRowStart) + i), lines[i], source);
		} else {
			const bool column = declaration == CssDeclarationId::GridColumn;
			setStyleValue(node, column ? Property::GridColumnStart : Property::GridRowStart, lines[0], source);
			setStyleValue(node, column ? Property::GridColumnEnd : Property::GridRowEnd, lines[1], source);
		}
		return true;
	}
	case CssDeclarationId::Grid:
	case CssDeclarationId::GridTemplate: {
		std::string rows, columns;
		if (!splitGridTemplate(value, rows, columns)) return true;
		applyGridTemplateValue(node, rows, false);
		applyGridTemplateValue(node, columns, true);
		return true;
	}
	case CssDeclarationId::GridTemplateColumns:
		applyGridTemplateValue(node, value, true);
		return true;
	case CssDeclarationId::GridTemplateRows:
		applyGridTemplateValue(node, value, false);
		return true;
#endif
	case CssDeclarationId::Ignored:
	case CssDeclarationId::Content:
	case CssDeclarationId::Animation:
	case CssDeclarationId::Transition:
	case CssDeclarationId::AnimationPlayState:
		return true;
	case CssDeclarationId::Width:
		setSizeValue(node, Property::Width, Property::WidthPercent, value, LengthAxis::Horizontal, source);
		return true;
	case CssDeclarationId::Height:
		setSizeValue(node, Property::Height, Property::HeightPercent, value, LengthAxis::Vertical, source);
		return true;
	case CssDeclarationId::MinWidth:
		setLengthStyleValue(node, value, Property::MinWidth, parseLengthForNode(value, nodeId, LengthAxis::Horizontal), source);
		return true;
	case CssDeclarationId::MinHeight:
		setLengthStyleValue(node, value, Property::MinHeight, parseLengthForNode(value, nodeId, LengthAxis::Vertical), source);
		return true;
	case CssDeclarationId::MaxWidth:
		setLengthStyleValue(node, value, Property::MaxWidth, value == "none" ? kUnset : parseLengthForNode(value, nodeId, LengthAxis::Horizontal), source);
		return true;
	case CssDeclarationId::MaxHeight:
		setLengthStyleValue(node, value, Property::MaxHeight, value == "none" ? kUnset : parseLengthForNode(value, nodeId, LengthAxis::Vertical), source);
		return true;
	case CssDeclarationId::Flex: {
		CssCompiledValue compiled;
		if (!compileFlexShorthandValue(value, compiled)) return true;
		setStyleValue(node, Property::Flex, compiled.values[0], source);
		setStyleValue(node, Property::FlexShrink, compiled.values[1], source);
		setFlexBasisValue(node, compiled.aux != 0, compiled.lengths[0], source);
		return true;
	}
	case CssDeclarationId::FlexGrow:
		setStyleValue(node, Property::Flex, rawNumber(std::strtod(value.c_str(), nullptr)), source);
		return true;
	case CssDeclarationId::FlexShrink:
		setStyleValue(node, Property::FlexShrink, rawNumber(std::strtod(value.c_str(), nullptr)), source);
		return true;
	case CssDeclarationId::FlexBasis: {
		CssCompiledValue compiled;
		if (compileFlexBasisValue(value, compiled)) setFlexBasisValue(node, compiled.aux != 0, compiled.lengths[0], source);
		return true;
	}
	case CssDeclarationId::MarginInline:
	case CssDeclarationId::MarginBlock:
	case CssDeclarationId::PaddingInline:
	case CssDeclarationId::PaddingBlock:
	case CssDeclarationId::InsetInline:
	case CssDeclarationId::InsetBlock:
	case CssDeclarationId::BorderInline:
	case CssDeclarationId::BorderBlock:
	case CssDeclarationId::BorderInlineWidth:
	case CssDeclarationId::BorderBlockWidth:
	case CssDeclarationId::BorderInlineColor:
	case CssDeclarationId::BorderBlockColor:
	case CssDeclarationId::BorderInlineStyle:
	case CssDeclarationId::BorderBlockStyle:
	{
		const LogicalPair *pair = logicalPairFor(nullptr, declaration);
		if (!pair) return true;
		const auto parts = pair->split ? splitFunctionAwareWords(value) : std::vector<std::string>{value};
		if (parts.empty() || parts.size() > 2) return true;
		applyKnownResolvedPropertyWithSource(node, flowRelativeDeclaration(node.id(), pair->first), parts[0], source);
		applyKnownResolvedPropertyWithSource(node, flowRelativeDeclaration(node.id(), pair->second), parts.size() > 1 ? parts[1] : parts[0], source);
		return true;
	}
	case CssDeclarationId::Padding:
	case CssDeclarationId::PaddingTop:
	case CssDeclarationId::PaddingRight:
	case CssDeclarationId::PaddingBottom:
	case CssDeclarationId::PaddingLeft:
	case CssDeclarationId::Margin:
	case CssDeclarationId::MarginTop:
	case CssDeclarationId::MarginRight:
	case CssDeclarationId::MarginBottom:
	case CssDeclarationId::MarginLeft: {
		const bool padding = declaration >= CssDeclarationId::Padding && declaration <= CssDeclarationId::PaddingLeft;
		const bool all = declaration == CssDeclarationId::Padding || declaration == CssDeclarationId::Margin;
		const auto parts = splitFunctionAwareWords(value);
		if (parts.empty() || parts.size() > (all ? 4u : 1u)) return true;
		CssLengthSpec lengths[4];
		for (std::size_t i = 0; i < parts.size(); ++i)
			if (!parseCompiledLengthSpec(parts[i], lengths[i], !padding)) return true;
		for (int side = 0; side < 4; ++side) {
			if (!all && side != static_cast<int>(declaration) - static_cast<int>(padding ? CssDeclarationId::PaddingTop : CssDeclarationId::MarginTop)) continue;
			const int index = all ? (side == 0 ? 0 : side == 1 ? (parts.size() > 1 ? 1 : 0) : side == 2 ? (parts.size() > 2 ? 2 : 0) : (parts.size() > 3 ? 3 : parts.size() > 1 ? 1 : 0)) : 0;
			setBoxLengthValue(node, padding, side, lengths[index], source);
		}
		return true;
	}
	case CssDeclarationId::Position:
		setStyleValue(node, Property::Position, positionValue(value), source);
		return true;
	case CssDeclarationId::Inset: {
		const BoxLengths box = parseBoxLengths(value, nodeId);
		setStyleValue(node, Property::Top, box.top, source);
		setStyleValue(node, Property::Right, box.right, source);
		setStyleValue(node, Property::Bottom, box.bottom, source);
		setStyleValue(node, Property::Left, box.left, source);
		return true;
	}
	case CssDeclarationId::Top:
		setPositionOffsetValue(node, Property::Top, Property::TopPercent, value, LengthAxis::Vertical, source);
		return true;
	case CssDeclarationId::Right:
		setPositionOffsetValue(node, Property::Right, Property::RightPercent, value, LengthAxis::Horizontal, source);
		return true;
	case CssDeclarationId::Bottom:
		setPositionOffsetValue(node, Property::Bottom, Property::BottomPercent, value, LengthAxis::Vertical, source);
		return true;
	case CssDeclarationId::Left:
		setPositionOffsetValue(node, Property::Left, Property::LeftPercent, value, LengthAxis::Horizontal, source);
		return true;
	case CssDeclarationId::ZIndex: {
		int level;
		if (parseZIndex(value, level)) setStyleValue(node, Property::ZIndex, level, source);
		return true;
	}
	case CssDeclarationId::ActiveBackgroundColor:
		setStyleValue(node, Property::ActiveBackgroundColor, parseColorStyleValue(value), source);
		setStyleValue(node, Property::HasActiveBackground, 1, source);
		return true;
	case CssDeclarationId::BackgroundColor: {
		const auto lower = toLowerAscii(trimCssValue(value));
		const ParsedCssColor color = parseCssColor(lower == "initial" || lower == "unset" ? "transparent" : value);
		if (color.valid) {
			setStyleValue(node, Property::BackgroundColor, cssColorStyleValue(color), source);
			setStyleValue(node, Property::BackgroundAlpha, color.a, source);
			setStyleValue(node, Property::HasBackground, 1, source);
		}
		return true;
	}
	case CssDeclarationId::BackgroundImage:
		applyBackgroundValue(node, value, source, false);
		return true;
	case CssDeclarationId::Background:
		applyBackgroundValue(node, value, source);
		return true;
	case CssDeclarationId::BackgroundSize:
		applyBackgroundSizeValue(node, value);
		return true;
	case CssDeclarationId::BackgroundPosition:
	case CssDeclarationId::BackgroundRepeat:
	case CssDeclarationId::BackgroundAttachment:
	case CssDeclarationId::BackgroundOrigin:
		return false; // Placement declarations are handled before this switch.
	case CssDeclarationId::ObjectFit:
		setStyleValue(node, Property::ImageFit, imageFitValue(value), source);
		return true;
	case CssDeclarationId::Color:
		applyTextColorValue(node, value, source);
		return true;
	case CssDeclarationId::Opacity:
		setStyleValue(node, Property::Opacity, parseOpacity(value), source);
		return true;
	case CssDeclarationId::SvgFill:
	case CssDeclarationId::SvgStroke:
	case CssDeclarationId::SvgStrokeWidth:
	case CssDeclarationId::SvgFillOpacity:
	case CssDeclarationId::SvgStrokeOpacity:
	case CssDeclarationId::SvgStrokeLinecap:
	case CssDeclarationId::SvgStrokeLinejoin:
	case CssDeclarationId::SvgFillRule: {
#if GEA_UI_SVG
		Property property = Property::Count;
		int encoded = 0;
		if (svg::cssDeclarationValue(declaration, value.c_str(), property, encoded)) setStyleValue(node, property, encoded, source);
#endif
		return true;
	}
	case CssDeclarationId::BorderColor:
		applyBorderColorValue(node, value, source);
		return true;
	case CssDeclarationId::Border:
		applyBorderShorthand(node, value, source);
		return true;
	case CssDeclarationId::BorderWidth: {
		CssCompiledValue compiled;
		if (compileBorderWidthBox(value, compiled)) applyBorderWidthBox(node, compiled, source);
		return true;
	}
	case CssDeclarationId::BorderTop:
		applyBorderSideShorthand(node, 0, value, source);
		return true;
	case CssDeclarationId::BorderRight:
		applyBorderSideShorthand(node, 1, value, source);
		return true;
	case CssDeclarationId::BorderBottom:
		applyBorderSideShorthand(node, 2, value, source);
		return true;
	case CssDeclarationId::BorderLeft:
		applyBorderSideShorthand(node, 3, value, source);
		return true;
	case CssDeclarationId::BorderTopWidth:
		if (const int width = parseBorderWidth(value, nodeId); width >= 0) setLengthStyleValue(node, value, Property::BorderTopWidth, width, source);
		return true;
	case CssDeclarationId::BorderRightWidth:
		if (const int width = parseBorderWidth(value, nodeId); width >= 0) setLengthStyleValue(node, value, Property::BorderRightWidth, width, source);
		return true;
	case CssDeclarationId::BorderBottomWidth:
		if (const int width = parseBorderWidth(value, nodeId); width >= 0) setLengthStyleValue(node, value, Property::BorderBottomWidth, width, source);
		return true;
	case CssDeclarationId::BorderLeftWidth:
		if (const int width = parseBorderWidth(value, nodeId); width >= 0) setLengthStyleValue(node, value, Property::BorderLeftWidth, width, source);
		return true;
	case CssDeclarationId::BorderTopColor:
		applyBorderSideColorValue(node, 0, value, source);
		return true;
	case CssDeclarationId::BorderRightColor:
		applyBorderSideColorValue(node, 1, value, source);
		return true;
	case CssDeclarationId::BorderBottomColor:
		applyBorderSideColorValue(node, 2, value, source);
		return true;
	case CssDeclarationId::BorderLeftColor:
		applyBorderSideColorValue(node, 3, value, source);
		return true;
	case CssDeclarationId::BorderRadius:
		applyBorderRadiusValue(node, value, source);
		return true;
	case CssDeclarationId::BorderTopLeftRadius:
		setBorderRadiusCornerValue(node, 0, value, source);
		return true;
	case CssDeclarationId::BorderTopRightRadius:
		setBorderRadiusCornerValue(node, 1, value, source);
		return true;
	case CssDeclarationId::BorderBottomRightRadius:
		setBorderRadiusCornerValue(node, 2, value, source);
		return true;
	case CssDeclarationId::BorderBottomLeftRadius:
		setBorderRadiusCornerValue(node, 3, value, source);
		return true;
	case CssDeclarationId::FontFamily: {
		setStyleValue(node, Property::FontId, fontFamilyValue(value), source);
		return true;
	}
	case CssDeclarationId::Font: {
		ParsedFontShorthand font;
		if (!parseFontShorthand(value, font)) return true;
#if GEA_CSS_FONT_STRETCH
		setStyleValue(node, Property::FontStretch, 1000, source);
#endif
		setStyleValue(node, Property::FontWeight, font.weight, source);
		setStyleValue(node, Property::FontId, fontFamilyValue(font.family), source);
		setLengthStyleValue(node, font.size, Property::FontSize, fontSizeValue(font.size, nodeId), source);
		setAuthoredLineHeightValue(node, font.lineHeight, source);
		return true;
	}
	case CssDeclarationId::FontSize:
		setLengthStyleValue(node, value, Property::FontSize, fontSizeValue(value, nodeId), source);
		return true;
#if GEA_CSS_FONT_STRETCH
	case CssDeclarationId::FontStretch: {
		const int stretch = fontStretchValue(value);
		if (stretch > 0) setStyleValue(node, Property::FontStretch, stretch, source);
		return true;
	}
#endif
	case CssDeclarationId::FontWeight:
		setStyleValue(node, Property::FontWeight, fontWeightValue(value), source);
		return true;
	case CssDeclarationId::LineHeight:
		setAuthoredLineHeightValue(node, value, source);
		return true;
	case CssDeclarationId::TextAlign:
		setStyleValue(node, Property::TextAlign, textAlignValue(value), source);
		return true;
	case CssDeclarationId::TextAlignLast:
		setStyleValue(node, Property::TextAlignLast, textAlignLastValue(value), source);
		return true;
	case CssDeclarationId::TextWrap:
	case CssDeclarationId::TextWrapStyle:
		if (const int style = textWrapStyleValue(value, declaration == CssDeclarationId::TextWrap); style >= 0)
			setStyleValue(node, Property::TextWrapStyle, style, source);
		return true;
	case CssDeclarationId::VerticalAlign:
		if (const int align = verticalAlignValue(value); align >= 0) setStyleValue(node, Property::VerticalAlign, align, source);
		return true;
#if GEA_CSS_TABLES
	case CssDeclarationId::BorderSpacing: {
		// One length for both axes, or horizontal then vertical (CSS 2.2 17.6.1).
		const auto lengths = splitWords(trimCssValue(value));
		if (lengths.empty() || lengths.size() > 2) return true;
		const int x = std::clamp(parseLengthForNode(lengths[0], nodeId, LengthAxis::None), 0, 32767);
		const int y = lengths.size() > 1 ? std::clamp(parseLengthForNode(lengths[1], nodeId, LengthAxis::None), 0, 32767) : x;
		setStyleValue(node, Property::BorderSpacing, x | (y << 16), source);
		return true;
	}
	case CssDeclarationId::BorderCollapse:
		setStyleValue(node, Property::BorderCollapse, toLowerAscii(trimCssValue(value)) == "collapse", source);
		return true;
#endif
	case CssDeclarationId::TextDecoration:
		setStyleValue(node, Property::TextDecoration, textDecorationValue(value), source);
		return true;
	case CssDeclarationId::TextTransform:
		setStyleValue(node, Property::TextTransform, textTransformValue(value), source);
		return true;
	case CssDeclarationId::LetterSpacing:
		applyLetterSpacingValue(node, value, source);
		return true;
	case CssDeclarationId::BorderStyle:
		applyBorderStyleValue(node, -1, value, source);
		return true;
	case CssDeclarationId::BorderTopStyle:
	case CssDeclarationId::BorderRightStyle:
	case CssDeclarationId::BorderBottomStyle:
	case CssDeclarationId::BorderLeftStyle:
		applyBorderStyleValue(node, static_cast<int>(declaration) - static_cast<int>(CssDeclarationId::BorderTopStyle), value, source);
		return true;
	case CssDeclarationId::WhiteSpace:
		setStyleValue(node, Property::WhiteSpace, whiteSpaceValue(value), source);
		return true;
	case CssDeclarationId::TextOverflow:
		setStyleValue(node, Property::TextOverflow, textOverflowValue(value), source);
		return true;
#if GEA_CSS_TRANSFORMS
	case CssDeclarationId::TransformStyle: {
		const auto lower = toLowerAscii(trimCssValue(value));
		if (lower == "flat" || lower == "preserve-3d" || lower == "initial" || lower == "unset")
			setStyleValue(node, Property::TransformStyle, lower == "preserve-3d", source);
		return true;
	}
#endif
	case CssDeclarationId::Visibility: {
		const int visibility = visibilityValue(value);
		if (visibility >= 0) setStyleValue(node, Property::Visibility, visibility, source);
		return true;
	}
	case CssDeclarationId::BackfaceVisibility:
		setStyleValue(node, Property::Backface, backfaceValue(value), source);
		return true;
	case CssDeclarationId::PointerEvents:
		setStyleValue(node, Property::PointerEvents, pointerEventsValue(value), source);
		return true;
	case CssDeclarationId::Overflow: {
		const auto raw = trimCssValue(value);
		const auto split = raw.find_first_of(" \t\r\n\f");
		const int x = overflowValue(raw.substr(0, split));
		const int y = split == std::string::npos ? x : overflowValue(raw.substr(split));
		if (x < 0 || y < 0) return true;
		setStyleValue(node, Property::OverflowX, x, source);
		setStyleValue(node, Property::OverflowY, y, source);
		return true;
	}
	case CssDeclarationId::OverflowX:
	case CssDeclarationId::OverflowY: {
		const int parsed = overflowValue(value);
		if (parsed >= 0) setStyleValue(node, declaration == CssDeclarationId::OverflowX ? Property::OverflowX : Property::OverflowY, parsed, source);
		return true;
	}
	case CssDeclarationId::MaskImage:
		setStyleValue(node, Property::MaskRightFadeWidth, parseRightFadeMaskWidth(value, nodeId), source);
		return true;
#if GEA_CSS_TRANSFORMS
	case CssDeclarationId::Translate: {
		std::string function;
		if (individualTranslateFunction(value, function)) setIndividualTranslation(node, parseTransformComponents(function, nodeId), source);
		return true;
	}
	case CssDeclarationId::Transform:
		setTransformComponents(node, toLowerAscii(trimCssValue(value)) == "inherit" ? inheritedTransformComponents(nodeId)
		                                                                          : parseTransformComponents(value, nodeId), source);
		return true;
	case CssDeclarationId::Rotate: {
		IndividualRotation rotation;
		if (parseIndividualRotation(value, rotation))
			setIndividualRotation(node, rotation, toLowerAscii(trimCssValue(value)) != "none", source);
		return true;
	}
	case CssDeclarationId::Scale: {
		int scale[3];
		if (parseIndividualScale(value, scale))
			setIndividualScale(node, scale, toLowerAscii(trimCssValue(value)) != "none", source);
		return true;
	}
#endif
	case CssDeclarationId::Filter:
		setStyleValue(node, Property::FilterPresent, toLowerAscii(value).find("blur(") != std::string::npos, source);
		setStyleValue(node, Property::FilterBlur, parseFilterBlurRadius(value, nodeId), source);
		return true;
	case CssDeclarationId::BoxShadow:
		applyBoxShadowValue(node, value, source);
		return true;
#if GEA_CSS_TRANSFORMS
	case CssDeclarationId::TransformOrigin: {
		const auto parts = splitWords(value);
		setStyleValue(node, Property::TransformOriginX, parseOriginPart(parts.empty() ? "" : parts[0], 500), source);
		setStyleValue(node, Property::TransformOriginY, parseOriginPart(parts.size() < 2 ? "" : parts[1], 500), source);
		return true;
	}
	case CssDeclarationId::Perspective:
		setLengthStyleValue(node, value, Property::Perspective, parseLengthForNode(value, nodeId, LengthAxis::Horizontal), source);
		return true;
	case CssDeclarationId::PerspectiveOrigin: {
		const auto parts = splitWords(value);
		setStyleValue(node, Property::PerspectiveOriginX, parseOriginPart(parts.empty() ? "" : parts[0], 500), source);
		setStyleValue(node, Property::PerspectiveOriginY, parseOriginPart(parts.size() < 2 ? "" : parts[1], 500), source);
		return true;
	}
#endif
	case CssDeclarationId::Unknown:
	case CssDeclarationId::Custom:
		return false;
	}
	return false;
}

const CssCompiledValue *compiledCssValueForHandle(std::uint16_t handle)
{
	const auto &list = compiledCssValues();
	return handle < list.size() ? &list[handle] : nullptr;
}

const CssCompiledBackground *compiledCssBackgroundForHandle(std::uint16_t handle)
{
	const auto &list = compiledCssBackgrounds();
	return handle < list.size() ? &list[handle] : nullptr;
}

const CssCompiledGridTemplate *compiledCssGridTemplateForHandle(std::uint16_t handle)
{
	const auto &list = compiledCssGridTemplates();
	return handle < list.size() ? &list[handle] : nullptr;
}

int percentPermille(const CssLengthSpec &length)
{
	return roundToInt(static_cast<double>(length.value) * 10.0);
}

void setCompiledSizeValue(NodeHandle node,
                          Property lengthProperty,
                          Property percentProperty,
                          const CssLengthSpec &length,
                          LengthAxis axis,
                          StyleApplicationSource source)
{
	if (length.unit == CssLengthUnit::Expression && lengthNeedsLayout(length, node.id()) &&
	    !resolveCompiledLengthForNodeDetailed(length, node.id(), axis).isPercent) {
		setStyleValue(node, lengthProperty == Property::Width ? Property::WidthExpression : Property::HeightExpression,
		              static_cast<int>(length.value), source);
		return;
	}
	const ResolvedCssLength resolved = resolveCompiledLengthForNodeDetailed(length, node.id(), axis);
	if (resolved.isAuto) {
		setStyleValue(node, lengthProperty, kUnset, source);
		setStyleValue(node, percentProperty, kUnset, source);
		return;
	}
	if (resolved.isPercent)
		setStyleValue(node, percentProperty, roundToInt(resolved.value), source);
	else
		setLengthStyleValue(node, length, lengthProperty, roundToInt(resolved.value), source);
}

void setCompiledPositionOffsetValue(NodeHandle node,
                                    Property lengthProperty,
                                    Property percentProperty,
                                    const CssLengthSpec &length,
                                    LengthAxis axis,
                                    StyleApplicationSource source)
{
	const ResolvedCssLength resolved = resolveCompiledLengthForNodeDetailed(length, node.id(), axis);
	if (resolved.isPercent)
		setStyleValue(node, percentProperty, roundToInt(resolved.value), source);
	else
		setLengthStyleValue(node, length, lengthProperty, roundToInt(resolved.value), source);
}

void setCompiledBorderRadiusCornerValue(NodeHandle node,
                                        int corner,
                                        const CssLengthSpec &length,
                                        StyleApplicationSource source)
{
	const ResolvedCssLength resolved = resolveCompiledLengthForNodeDetailed(length, node.id(), LengthAxis::None);
	if (resolved.isPercent)
		setStyleValue(node, borderRadiusPercentProperty(corner), roundToInt(resolved.value), source);
	else
		setLengthStyleValue(node, length, borderRadiusLengthProperty(corner), roundToInt(resolved.value), source);
}

void resolveCompiledTranslate(const CssLengthSpec &length,
                              int nodeId,
                              LengthAxis axis,
                              int &px,
                              int &percent)
{
	const ResolvedCssLength resolved = resolveCompiledLengthForNodeDetailed(length, nodeId, axis);
	if (resolved.isPercent) {
		px = 0;
		percent = roundToInt(resolved.value);
		return;
	}
	px = roundToInt(resolved.value);
	percent = 0;
}

TransformComponents transformFromCompiled(const CssCompiledValue &compiled, int nodeId)
{
	TransformComponents t;
	t.translateOuterAxes = (compiled.flags >> 10) & 7;
	t.rotateX = compiled.values[0];
	t.rotateY = compiled.values[1];
	t.rotateZ = compiled.values[2];
	t.scaleX = compiled.values[3];
	t.scaleY = compiled.values[4];
	t.scaleZ = compiled.values[5];
	t.hasRotateX = (compiled.flags & (1u << 0)) != 0;
	t.hasRotateY = (compiled.flags & (1u << 1)) != 0;
	t.hasRotateZ = (compiled.flags & (1u << 2)) != 0;
	t.hasTranslateX = (compiled.flags & (1u << 3)) != 0;
	t.hasTranslateY = (compiled.flags & (1u << 4)) != 0;
	t.hasTranslateZ = (compiled.flags & (1u << 5)) != 0;
	t.hasScaleX = (compiled.flags & (1u << 8)) != 0;
	t.hasScaleY = (compiled.flags & (1u << 9)) != 0;
	t.hasScaleZ = (compiled.flags & (1u << 13)) != 0;
	if (t.hasTranslateX)
		resolveCompiledTranslate(compiled.lengths[0], nodeId, LengthAxis::Horizontal, t.translateX, t.translateXPercent);
	if (t.hasTranslateY)
		resolveCompiledTranslate(compiled.lengths[1], nodeId, LengthAxis::Vertical, t.translateY, t.translateYPercent);
	if (t.hasTranslateZ) {
		t.translateZ = resolveCompiledLengthForNode(compiled.lengths[2], nodeId, LengthAxis::Horizontal);
	}
	return t;
}

bool applyCompiledColorValue(NodeHandle node,
                             CssDeclarationId declaration,
                             int styleColor,
                             int nativeColor,
                             int alpha,
                             StyleApplicationSource source)
{
	if (!node) return true;
	const int nodeId = node.id();
	Node &target = treeState().nodes[nodeId];
	switch (declaration) {
	case CssDeclarationId::Color:
		if (source == StyleApplicationSource::ClassRule && target.computedStyle().text_color == static_cast<style_color_t>(nativeColor) &&
		    target.computedStyle().text_alpha == static_cast<std::uint8_t>(alpha))
			return true;
		setStyleValueKnownTarget(node, target, Property::Color, styleColor, source);
#if GEA_CSS_TEXT_ALPHA
		setStyleValueKnownTarget(node, target, Property::ColorAlpha, alpha, source);
#endif
		markNodeDisplayCommandsDirtyForStyleApply(nodeId);
		return true;
		case CssDeclarationId::ActiveBackgroundColor:
			setStyleValueKnownTarget(node, target, Property::ActiveBackgroundColor, styleColor, source);
			setStyleValueKnownTarget(node, target, Property::HasActiveBackground, 1, source);
			return true;
	case CssDeclarationId::Background:
	case CssDeclarationId::BackgroundColor:
		if (declaration == CssDeclarationId::Background) {
			setStyleValue(node, Property::BackgroundImage, -1, source);
			setStyleValue(node, Property::BackgroundClip, 0, source);
			for (Property p : {Property::BackgroundSizeList, Property::BackgroundPositionList, Property::BackgroundRepeatList,
			                   Property::BackgroundAttachmentList, Property::BackgroundOriginList}) setStyleValue(node, p, -1, source);
		}
		setStyleValueKnownTarget(node, target, Property::BackgroundColor, styleColor, source);
		setStyleValueKnownTarget(node, target, Property::BackgroundAlpha, alpha, source);
		setStyleValueKnownTarget(node, target, Property::HasBackground, 1, source);
		markNodeDisplayCommandsDirtyForStyleApply(nodeId);
		return true;
	case CssDeclarationId::BorderColor:
		if (source == StyleApplicationSource::ClassRule && (target.computedStyle().border_color_flags & ~kBorderStyleFlagMask) == 16u && target.computedStyle().border_color == static_cast<style_color_t>(nativeColor) &&
		    target.computedStyle().border_alpha == static_cast<std::uint8_t>(alpha))
			return true;
		setStyleValueKnownTarget(node, target, Property::BorderColor, styleColor, source);
#if GEA_CSS_BORDER_ALPHA
		setStyleValue(node, Property::BorderAlpha, alpha, source);
#endif
		markNodeDisplayCommandsDirtyForStyleApply(nodeId);
		return true;
	case CssDeclarationId::BorderTopColor:
	case CssDeclarationId::BorderRightColor:
	case CssDeclarationId::BorderBottomColor:
	case CssDeclarationId::BorderLeftColor: {
			const int side = declaration == CssDeclarationId::BorderTopColor ? 0 :
			    declaration == CssDeclarationId::BorderRightColor ? 1 :
			    declaration == CssDeclarationId::BorderBottomColor ? 2 : 3;
			const RareStyle &current = rstyle(target.computedStyle());
			if (source == StyleApplicationSource::ClassRule && (target.computedStyle().border_color_flags & ~kBorderStyleFlagMask & (1u << side)) && !borderColorIsCurrent(target.computedStyle(), side) && current.border_side_color[side] == static_cast<style_color_t>(nativeColor) &&
			    current.border_side_alpha[side] == static_cast<std::uint8_t>(alpha))
				return true;
			setStyleValueKnownTarget(node, target, borderSideColorProperty(side), styleColor, source);
			setStyleValue(node, static_cast<Property>(static_cast<int>(Property::BorderTopAlpha) + side), alpha, source);
			markNodeDisplayCommandsDirtyForStyleApply(nodeId);
			return true;
		}
	default:
		return false;
	}
}

struct ResolvedCompiledCssColor {
	std::int32_t styleColor = 0;
	style_color_t nativeColor = 0;
	std::uint8_t alpha = 255;
};

bool resolveCompiledColorRef(int nodeId,
                             CssAtomId atom,
                             std::uint8_t hasFallback,
                             std::int32_t fallbackStyleColor,
                             style_color_t fallbackNativeColor,
                             std::uint8_t fallbackAlpha,
                             ResolvedCompiledCssColor &out)
{
	if (atom == kInvalidCssAtom) {
		out.styleColor = fallbackStyleColor;
		out.nativeColor = fallbackNativeColor;
		out.alpha = fallbackAlpha;
		return true;
	}
	if (const NodeCustomProperty *entry = lookupCustomPropertyEntry(nodeId, atom)) {
		if (entry->hasColor()) {
			out.styleColor = entry->colorStyle;
			out.nativeColor = static_cast<style_color_t>(entry->colorNative);
			out.alpha = entry->colorAlpha;
			return true;
		}
		const CachedCssColor color = cachedCssColorForValue(*entry->value);
		if (!color.valid) return false;
		out.styleColor = color.styleColor;
		out.nativeColor = static_cast<style_color_t>(color.nativeColor);
		out.alpha = color.alpha;
		return true;
	}
	if (hasFallback == 0) return false;
	out.styleColor = fallbackStyleColor;
	out.nativeColor = fallbackNativeColor;
	out.alpha = fallbackAlpha;
	return true;
}

bool resolveCompiledLinearGradientColors(const CssCompiledLinearGradient &input,
                                         int nodeId,
                                         CssCompiledLinearGradient &out)
{
	out = input;
	ResolvedCompiledCssColor color;
	if (!resolveCompiledColorRef(nodeId,
	                             input.fromColorAtom,
	                             input.fromColorHasFallback,
	                             input.fromStyleColor,
	                             input.fromNativeColor,
	                             input.fromAlpha,
	                             color))
		return false;
	out.fromStyleColor = color.styleColor;
	out.fromNativeColor = color.nativeColor;
	out.fromAlpha = color.alpha;

	if (input.hasMid) {
		if (!resolveCompiledColorRef(nodeId,
		                             input.midColorAtom,
		                             input.midColorHasFallback,
		                             0,
		                             input.midNativeColor,
		                             input.midAlpha,
		                             color))
			return false;
		out.midNativeColor = color.nativeColor;
		out.midAlpha = color.alpha;
	}

	if (!resolveCompiledColorRef(nodeId,
	                             input.toColorAtom,
	                             input.toColorHasFallback,
	                             0,
	                             input.toNativeColor,
	                             input.toAlpha,
	                             color))
		return false;
	out.toNativeColor = color.nativeColor;
	out.toAlpha = color.alpha;
	return true;
}

bool resolveCompiledRadialGradientColors(const CssCompiledRadialGradient &input,
                                         int nodeId,
                                         CssCompiledRadialGradient &out)
{
	out = input;
	ResolvedCompiledCssColor color;
	if (!resolveCompiledColorRef(nodeId,
	                             input.fromColorAtom,
	                             input.fromColorHasFallback,
	                             0,
	                             input.fromNativeColor,
	                             input.fromAlpha,
	                             color))
		return false;
	out.fromNativeColor = color.nativeColor;
	out.fromAlpha = color.alpha;
	if (!resolveCompiledColorRef(nodeId,
	                             input.toColorAtom,
	                             input.toColorHasFallback,
	                             0,
	                             input.toNativeColor,
	                             input.toAlpha,
	                             color))
		return false;
	out.toNativeColor = color.nativeColor;
	out.toAlpha = color.alpha;
	return true;
}

void applyCompiledLinearGradient(RareStyle &rs, const CssCompiledLinearGradient &gradient)
{
#if GEA_EMBEDDED_RENDERER_LINEAR_GRADIENTS || GEA_EMBEDDED_RENDERER_RADIAL_GRADIENTS
	rs.bg_gradient_from_color = gradient.fromNativeColor;
	rs.bg_gradient_mid_color = gradient.midNativeColor;
	rs.bg_gradient_to_color = gradient.toNativeColor;
	rs.bg_gradient_from_alpha = gradient.fromAlpha;
	rs.bg_gradient_mid_alpha = gradient.midAlpha;
	rs.bg_gradient_to_alpha = gradient.toAlpha;
	rs.bg_gradient_mid_stop = gradient.midStopPermille;
	rs.bg_gradient_to_stop = gradient.toStopPermille;
	rs.bg_gradient_has_mid = gradient.hasMid;
	rs.bg_gradient_angle = gradient.angleTenths;
	rs.bg_gradient_space = gradient.space;
#endif
}

void applyCompiledOverlayGradient(RareStyle &rs, const CssCompiledLinearGradient &gradient)
{
#if GEA_EMBEDDED_RENDERER_LINEAR_GRADIENTS || GEA_EMBEDDED_RENDERER_RADIAL_GRADIENTS
	rs.bg_overlay_gradient = 1;
	rs.bg_overlay_gradient_from_color = gradient.fromNativeColor;
	rs.bg_overlay_gradient_mid_color = gradient.midNativeColor;
	rs.bg_overlay_gradient_to_color = gradient.toNativeColor;
	rs.bg_overlay_gradient_from_alpha = gradient.fromAlpha;
	rs.bg_overlay_gradient_mid_alpha = gradient.midAlpha;
	rs.bg_overlay_gradient_to_alpha = gradient.toAlpha;
	rs.bg_overlay_gradient_mid_stop = gradient.midStopPermille;
	rs.bg_overlay_gradient_to_stop = gradient.toStopPermille;
	rs.bg_overlay_gradient_has_mid = gradient.hasMid;
	rs.bg_overlay_gradient_angle = gradient.angleTenths;
	rs.bg_overlay_gradient_space = gradient.space;
#endif
}

void applyCompiledRadialGradient(RareStyle &rs, const CssCompiledRadialGradient &gradient)
{
#if GEA_EMBEDDED_RENDERER_LINEAR_GRADIENTS || GEA_EMBEDDED_RENDERER_RADIAL_GRADIENTS
	rs.bg_radial_gradient = 1;
	rs.bg_radial_gradient_from_color = gradient.fromNativeColor;
	rs.bg_radial_gradient_to_color = gradient.toNativeColor;
	rs.bg_radial_gradient_from_alpha = gradient.fromAlpha;
	rs.bg_radial_gradient_to_alpha = gradient.toAlpha;
	rs.bg_radial_gradient_stop = gradient.stopPermille;
	rs.bg_radial_gradient_from_stop = gradient.fromStop;
	rs.bg_radial_gradient_units = gradient.units;
	rs.bg_radial_gradient_cx = gradient.cxPermille;
	rs.bg_radial_gradient_cy = gradient.cyPermille;
	rs.bg_radial_gradient_rx = gradient.rxPermille;
	rs.bg_radial_gradient_ry = gradient.ryPermille;
#endif
}

bool compiledLinearGradientMatches(const RareStyle &rs, const CssCompiledLinearGradient &gradient)
{
	return rs.bg_gradient_from_color == gradient.fromNativeColor &&
	       rs.bg_gradient_mid_color == gradient.midNativeColor &&
	       rs.bg_gradient_to_color == gradient.toNativeColor &&
	       rs.bg_gradient_from_alpha == gradient.fromAlpha &&
	       rs.bg_gradient_mid_alpha == gradient.midAlpha &&
	       rs.bg_gradient_to_alpha == gradient.toAlpha &&
	       rs.bg_gradient_mid_stop == gradient.midStopPermille &&
	       rs.bg_gradient_to_stop == gradient.toStopPermille &&
	       rs.bg_gradient_has_mid == gradient.hasMid &&
	       rs.bg_gradient_angle == gradient.angleTenths &&
	       rs.bg_gradient_space == gradient.space;
}

bool compiledOverlayGradientMatches(const RareStyle &rs,
                                    const CssCompiledLinearGradient &gradient,
                                    bool present)
{
	if (!present) return rs.bg_overlay_gradient == 0;
	return rs.bg_overlay_gradient == 1 &&
	       rs.bg_overlay_gradient_from_color == gradient.fromNativeColor &&
	       rs.bg_overlay_gradient_mid_color == gradient.midNativeColor &&
	       rs.bg_overlay_gradient_to_color == gradient.toNativeColor &&
	       rs.bg_overlay_gradient_from_alpha == gradient.fromAlpha &&
	       rs.bg_overlay_gradient_mid_alpha == gradient.midAlpha &&
	       rs.bg_overlay_gradient_to_alpha == gradient.toAlpha &&
	       rs.bg_overlay_gradient_mid_stop == gradient.midStopPermille &&
	       rs.bg_overlay_gradient_to_stop == gradient.toStopPermille &&
	       rs.bg_overlay_gradient_has_mid == gradient.hasMid &&
	       rs.bg_overlay_gradient_angle == gradient.angleTenths &&
	       rs.bg_overlay_gradient_space == gradient.space;
}

bool compiledRadialGradientMatches(const RareStyle &rs,
                                   const CssCompiledRadialGradient &gradient,
                                   bool present)
{
	if (!present) return rs.bg_radial_gradient == 0;
	return rs.bg_radial_gradient == 1 &&
	       rs.bg_radial_gradient_from_color == gradient.fromNativeColor &&
	       rs.bg_radial_gradient_to_color == gradient.toNativeColor &&
	       rs.bg_radial_gradient_from_alpha == gradient.fromAlpha &&
	       rs.bg_radial_gradient_to_alpha == gradient.toAlpha &&
	       rs.bg_radial_gradient_stop == gradient.stopPermille &&
	       rs.bg_radial_gradient_from_stop == gradient.fromStop &&
	       rs.bg_radial_gradient_units == gradient.units &&
	       rs.bg_radial_gradient_cx == gradient.cxPermille &&
	       rs.bg_radial_gradient_cy == gradient.cyPermille &&
	       rs.bg_radial_gradient_rx == gradient.rxPermille &&
	       rs.bg_radial_gradient_ry == gradient.ryPermille;
}

std::uint8_t resolveCompiledGridLineWidth(const CssLengthSpec &length, int nodeId, LengthAxis axis)
{
	const int px = resolveCompiledLengthForNode(length, nodeId, axis);
	if (px <= 0) return 0;
	return static_cast<std::uint8_t>(std::max(1, std::min(px, 255)));
}

bool backgroundImageIsValid(int handle, int nodeId)
{
	if (handle < 0) return true;
	const auto *background = compiledCssBackgroundForHandle(handle);
	if (!background) return false;
	CssCompiledLinearGradient gradient;
	CssCompiledRadialGradient radial;
	return (!background->hasGradient || resolveCompiledLinearGradientColors(background->gradient, nodeId, gradient)) &&
	       (!background->hasOverlayGradient || resolveCompiledLinearGradientColors(background->overlayGradient, nodeId, gradient)) &&
	       (!background->hasRadialGradient || resolveCompiledRadialGradientColors(background->radialGradient, nodeId, radial));
}

bool applyBackgroundImageToStyle(ComputedStyle &style, int handle, int nodeId)
{
	const auto *background = handle >= 0 ? compiledCssBackgroundForHandle(handle) : nullptr;
	if (handle >= 0 && !background) return false;
	CssCompiledLinearGradient gradient, overlay;
	CssCompiledRadialGradient radial;
	if (background) {
		if (background->hasGradient && !resolveCompiledLinearGradientColors(background->gradient, nodeId, gradient)) return false;
		if (background->hasOverlayGradient && !resolveCompiledLinearGradientColors(background->overlayGradient, nodeId, overlay)) return false;
		if (background->hasRadialGradient && !resolveCompiledRadialGradientColors(background->radialGradient, nodeId, radial)) return false;
	}
	std::uint8_t axes = background ? background->gridAxes : 0;
	const std::uint8_t lineX = background && background->hasGridLineX ? resolveCompiledGridLineWidth(background->gridLineX, nodeId, LengthAxis::None) : 0;
	const std::uint8_t lineY = background && background->hasGridLineY ? resolveCompiledGridLineWidth(background->gridLineY, nodeId, LengthAxis::None) : 0;
	if (!lineX) axes &= ~1u;
	if (!lineY) axes &= ~2u;
	const RareStyle &current = rstyle(style);
	const bool hasGradient = background && background->hasGradient;
#if GEA_CSS_BACKGROUND_IMAGES
	const std::int32_t imageList = background ? background->imageList : -1;
#else
	constexpr std::int32_t imageList = -1;
#endif
	if (current.bg_image_list == imageList &&
	    current.bg_gradient_layer == (background ? background->gradientLayer : 0) &&
	    current.bg_overlay_gradient_layer == (background ? background->overlayLayer : 0) &&
	    current.bg_radial_gradient_layer == (background ? background->radialLayer : 0) &&
	    current.bg_image_layer_count == (background ? background->layerCount : 1) &&
	    style.bg_fill == (hasGradient ? 1 : 0) &&
	    (!hasGradient || compiledLinearGradientMatches(current, gradient)) &&
	    compiledOverlayGradientMatches(current, overlay, background && background->hasOverlayGradient) &&
	    compiledRadialGradientMatches(current, radial, background && background->hasRadialGradient) &&
	    current.bg_grid_axes == axes &&
	    (!axes || (current.bg_grid_color == background->gridColor && current.bg_grid_alpha == background->gridAlpha &&
	               current.bg_grid_line_x == lineX && current.bg_grid_line_y == lineY))) return false;
	RareStyle &rs = rstyleMut(style);
#if GEA_CSS_BACKGROUND_LAYERS
	rs.bg_image_layer_count = background ? background->layerCount : 1;
#endif
#if GEA_CSS_BACKGROUND_IMAGES
	rs.bg_image_list = imageList;
#endif
#if GEA_EMBEDDED_RENDERER_LINEAR_GRADIENTS || GEA_EMBEDDED_RENDERER_RADIAL_GRADIENTS
	rs.bg_gradient_layer = background ? background->gradientLayer : 0;
	rs.bg_overlay_gradient_layer = background ? background->overlayLayer : 0;
	rs.bg_radial_gradient_layer = background ? background->radialLayer : 0;
#endif
#if GEA_EMBEDDED_RENDERER_LINEAR_GRADIENTS
	style.bg_fill = background && background->hasGradient ? 1 : 0;
#endif
#if GEA_EMBEDDED_RENDERER_LINEAR_GRADIENTS || GEA_EMBEDDED_RENDERER_RADIAL_GRADIENTS
	rs.bg_gradient_has_mid = 0;
	rs.bg_overlay_gradient = 0;
	rs.bg_radial_gradient = 0;
	rs.bg_grid_axes = 0;
	rs.bg_grid_color = 0;
	rs.bg_grid_alpha = 255;
	rs.bg_grid_line_x = rs.bg_grid_line_y = 0;
#endif
	if (background) {
		if (background->hasGradient) applyCompiledLinearGradient(rs, gradient);
		if (background->hasOverlayGradient) applyCompiledOverlayGradient(rs, overlay);
		if (background->hasRadialGradient) applyCompiledRadialGradient(rs, radial);
#if GEA_EMBEDDED_RENDERER_LINEAR_GRADIENTS || GEA_EMBEDDED_RENDERER_RADIAL_GRADIENTS
		rs.bg_grid_axes = background->gridAxes;
		rs.bg_grid_color = background->gridColor;
		rs.bg_grid_alpha = background->gridAlpha;
		rs.bg_grid_axes = axes;
		rs.bg_grid_line_x = lineX;
		rs.bg_grid_line_y = lineY;
#endif
	}
	return true;
}

bool applyCompiledBackgroundValue(NodeHandle node, int handle, CssDeclarationId declaration, StyleApplicationSource source)
{
	if (!compiledCssBackgroundForHandle(handle)) return false;
	applyBackgroundHandle(node, handle, declaration == CssDeclarationId::Background, source);
	return true;
}

bool applyRuntimeFlexValue(NodeHandle node,
                           int grow,
                           int shrink,
                           std::uint8_t hasBasis,
                           const CssLengthSpec &basis,
                           StyleApplicationSource source)
{
	if (!node) return false;
	const int nodeId = node.id();
	setStyleValue(node, Property::Flex, grow, source);
	setStyleValue(node, Property::FlexShrink, shrink, source);
	setFlexBasisValue(node, hasBasis != 0, basis, source);
	return true;
}

bool applyCompiledFlexValue(NodeHandle node, const CssCompiledValue &compiled, StyleApplicationSource source)
{
	if (compiled.kind != CssCompiledKind::Flex) return false;
	return applyRuntimeFlexValue(node,
	                             compiled.values[0],
	                             compiled.values[1],
	                             compiled.aux,
	                             compiled.lengths[0],
	                             source);
}

bool applyRuntimeFlexBasisValue(NodeHandle node,
                                std::uint8_t hasBasis,
                                const CssLengthSpec &basis,
                                StyleApplicationSource source)
{
	if (!node) return false;
	const int nodeId = node.id();
	setFlexBasisValue(node, hasBasis != 0, basis, source);
	return true;
}

bool applyCompiledFlexBasisValue(NodeHandle node, const CssCompiledValue &compiled, StyleApplicationSource source)
{
	if (compiled.kind != CssCompiledKind::FlexBasis) return false;
	return applyRuntimeFlexBasisValue(node, compiled.aux, compiled.lengths[0], source);
}

// CSS `letter-spacing`: a length (px, em, rem, calc(), ...) resolved against
// this element's font when the declaration applies and kept in hundredths of
// a layout pixel, so 0.05em at 13px stays 0.65px instead of rounding to 1px.
// Percentages are not valid lengths here and leave the value unchanged.
bool applyLetterSpacingLength(NodeHandle node, const CssLengthSpec &length, StyleApplicationSource source)
{
	if (!node) return false;
	if (length.unit == CssLengthUnit::Invalid || length.unit == CssLengthUnit::Percent ||
	    length.unit == CssLengthUnit::Auto) return false;
	const double px = resolveCompiledLengthPixels(length, node.id(), LengthAxis::Horizontal);
	if (!std::isfinite(px)) return false;
	setStyleValue(node, Property::LetterSpacing, static_cast<int>(std::lround(std::clamp(px * 100.0, -32768.0, 32767.0))), source);
	return true;
}

bool applyLetterSpacingValue(NodeHandle node, const std::string &value, StyleApplicationSource source)
{
	if (!node) return false;
	const std::string lower = toLowerAscii(trimCssValue(value));
	if (lower == "normal" || lower == "initial") {
		setStyleValue(node, Property::LetterSpacing, 0, source);
		return true;
	}
	if (lower == "inherit" || lower == "unset") {
		const int parent = Tree::instance().node(node.id()).parent;
		setStyleValue(node, Property::LetterSpacing,
		              parent >= 0 ? Tree::instance().node(parent).computedStyle().letter_spacing : 0, source);
		return true;
	}
	CssLengthSpec length;
	if (!parseCompiledLengthSpec(value, length)) return false;
	return applyLetterSpacingLength(node, length, source);
}

// `border-style` / `border-<side>-style`: one keyword per side, stored in the
// per-side style codes border shorthands write. `none`/`hidden` stop the side
// drawing: its used border width becomes 0 (see borderSideHasStyle).
int borderStyleKeywordValue(const std::string &raw)
{
	const std::string token = toLowerAscii(trimCssValue(raw));
	if (token == "none" || token == "hidden") return kBorderStyleNone;
	if (token == "solid" || token == "double") return 0;
	if (token == "groove") return 1;
	if (token == "ridge") return 2;
	if (token == "inset") return 3;
	if (token == "outset") return 4;
	if (token == "dashed") return kBorderStyleDashed;
	if (token == "dotted") return kBorderStyleDotted;
	return -1;
}

void applyBorderStyleValue(NodeHandle node, int side, const std::string &value, StyleApplicationSource source)
{
	if (!node) return;
	const auto parts = splitWords(value);
	if (parts.empty() || parts.size() > 4) return;
	int sides[4];
	for (std::size_t i = 0; i < parts.size(); ++i) sides[i] = borderStyleKeywordValue(parts[i]);
	if (parts.size() < 2) sides[1] = sides[0];
	if (parts.size() < 3) sides[2] = sides[0];
	if (parts.size() < 4) sides[3] = sides[1];
	if (side >= 0) {
		if (sides[0] >= 0) setStyleValue(node, static_cast<Property>(static_cast<int>(Property::BorderTopRelief) + side), sides[0], source);
		return;
	}
	for (int edge = 0; edge < 4; ++edge)
		if (sides[edge] >= 0) setStyleValue(node, static_cast<Property>(static_cast<int>(Property::BorderTopRelief) + edge), sides[edge], source);
}

bool applyRuntimeLengthValue(NodeHandle node,
                             CssDeclarationId declaration,
                             const CssLengthSpec &length,
                             StyleApplicationSource source)
{
	if (!node) return false;
	const int nodeId = node.id();
	if ((declaration >= CssDeclarationId::MarginTop && declaration <= CssDeclarationId::MarginLeft) ||
	    (declaration >= CssDeclarationId::PaddingTop && declaration <= CssDeclarationId::PaddingLeft)) {
		const bool padding = declaration >= CssDeclarationId::PaddingTop && declaration <= CssDeclarationId::PaddingLeft;
		const int side = static_cast<int>(declaration) - static_cast<int>(padding ? CssDeclarationId::PaddingTop : CssDeclarationId::MarginTop);
		setBoxLengthValue(node, padding, side, length, source);
		return true;
	}
	switch (declaration) {
	case CssDeclarationId::Gap:
		setGapLengthValues(node, declaration, length, length, source);
		return true;
	case CssDeclarationId::MinWidth: setLengthStyleValue(node, length, Property::MinWidth, resolveCompiledLengthForNode(length, nodeId, LengthAxis::Horizontal), source); return true;
	case CssDeclarationId::MinHeight: setLengthStyleValue(node, length, Property::MinHeight, resolveCompiledLengthForNode(length, nodeId, LengthAxis::Vertical), source); return true;
	case CssDeclarationId::MaxWidth: setLengthStyleValue(node, length, Property::MaxWidth, resolveCompiledLengthForNode(length, nodeId, LengthAxis::Horizontal), source); return true;
	case CssDeclarationId::MaxHeight: setLengthStyleValue(node, length, Property::MaxHeight, resolveCompiledLengthForNode(length, nodeId, LengthAxis::Vertical), source); return true;
	case CssDeclarationId::PaddingTop: setLengthStyleValue(node, length, Property::PaddingTop, resolveCompiledLengthForNode(length, nodeId, LengthAxis::Vertical), source); return true;
	case CssDeclarationId::PaddingRight: setLengthStyleValue(node, length, Property::PaddingRight, resolveCompiledLengthForNode(length, nodeId, LengthAxis::Horizontal), source); return true;
	case CssDeclarationId::PaddingBottom: setLengthStyleValue(node, length, Property::PaddingBottom, resolveCompiledLengthForNode(length, nodeId, LengthAxis::Vertical), source); return true;
	case CssDeclarationId::PaddingLeft: setLengthStyleValue(node, length, Property::PaddingLeft, resolveCompiledLengthForNode(length, nodeId, LengthAxis::Horizontal), source); return true;
	case CssDeclarationId::MarginTop: setLengthStyleValue(node, length, Property::MarginTop, resolveCompiledLengthForNode(length, nodeId, LengthAxis::Vertical), source); return true;
	case CssDeclarationId::MarginRight: setLengthStyleValue(node, length, Property::MarginRight, resolveCompiledLengthForNode(length, nodeId, LengthAxis::Horizontal), source); return true;
	case CssDeclarationId::MarginBottom: setLengthStyleValue(node, length, Property::MarginBottom, resolveCompiledLengthForNode(length, nodeId, LengthAxis::Vertical), source); return true;
	case CssDeclarationId::MarginLeft: setLengthStyleValue(node, length, Property::MarginLeft, resolveCompiledLengthForNode(length, nodeId, LengthAxis::Horizontal), source); return true;
	case CssDeclarationId::BorderWidth: if (const int width = resolveBorderWidth(length, nodeId); width >= 0) {
		setUniformBorderWidth(node, width, source);
		if (source == StyleApplicationSource::Inline && length.unit == CssLengthUnit::Px)
			ensureRareData(node.id()).inlineStyles.setCssPixels(Property::BorderWidth, length.value);
	} return true;
	case CssDeclarationId::BorderTopWidth: if (const int width = resolveBorderWidth(length, nodeId); width >= 0) setLengthStyleValue(node, length, Property::BorderTopWidth, width, source); return true;
	case CssDeclarationId::BorderRightWidth: if (const int width = resolveBorderWidth(length, nodeId); width >= 0) setLengthStyleValue(node, length, Property::BorderRightWidth, width, source); return true;
	case CssDeclarationId::BorderBottomWidth: if (const int width = resolveBorderWidth(length, nodeId); width >= 0) setLengthStyleValue(node, length, Property::BorderBottomWidth, width, source); return true;
	case CssDeclarationId::BorderLeftWidth: if (const int width = resolveBorderWidth(length, nodeId); width >= 0) setLengthStyleValue(node, length, Property::BorderLeftWidth, width, source); return true;
	case CssDeclarationId::FontSize:
		setLengthStyleValue(node, length, Property::FontSize, resolveFontSizeLength(length, nodeId), source);
		return true;
	case CssDeclarationId::LetterSpacing:
		applyLetterSpacingLength(node, length, source);
		return true;
#if GEA_CSS_TRANSFORMS
	case CssDeclarationId::Perspective: setLengthStyleValue(node, length, Property::Perspective, resolveCompiledLengthForNode(length, nodeId, LengthAxis::Horizontal), source); return true;
#endif
	case CssDeclarationId::MaskImage:
		setLengthStyleValue(node, length,
		              Property::MaskRightFadeWidth,
		              std::max(0, resolveCompiledLengthForNode(length, nodeId, LengthAxis::Horizontal)),
		              source);
		return true;
	default:
		return false;
	}
}

bool applyCompiledLengthValue(NodeHandle node, const CssCompiledValue &compiled, StyleApplicationSource source)
{
	if (compiled.kind != CssCompiledKind::Length) return false;
	return applyRuntimeLengthValue(node, compiled.declaration, compiled.lengths[0], source);
}

bool applyRuntimeSizeValue(NodeHandle node,
                           CssDeclarationId declaration,
                           const CssLengthSpec &length,
                           StyleApplicationSource source)
{
	if (!node) return false;
	if (declaration == CssDeclarationId::Width) {
		setCompiledSizeValue(node, Property::Width, Property::WidthPercent, length, LengthAxis::Horizontal, source);
		return true;
	}
	if (declaration == CssDeclarationId::Height) {
		setCompiledSizeValue(node, Property::Height, Property::HeightPercent, length, LengthAxis::Vertical, source);
		return true;
	}
	return false;
}

bool applyCompiledSizeValue(NodeHandle node, const CssCompiledValue &compiled, StyleApplicationSource source)
{
	if (compiled.kind != CssCompiledKind::Size) return false;
	return applyRuntimeSizeValue(node, compiled.declaration, compiled.lengths[0], source);
}

bool applyRuntimePositionOffsetValue(NodeHandle node,
                                     CssDeclarationId declaration,
                                     const CssLengthSpec &length,
                                     StyleApplicationSource source)
{
	if (!node) return false;
	if (declaration == CssDeclarationId::Top) {
		setCompiledPositionOffsetValue(node, Property::Top, Property::TopPercent, length, LengthAxis::Vertical, source);
		return true;
	}
	if (declaration == CssDeclarationId::Right) {
		setCompiledPositionOffsetValue(node, Property::Right, Property::RightPercent, length, LengthAxis::Horizontal, source);
		return true;
	}
	if (declaration == CssDeclarationId::Bottom) {
		setCompiledPositionOffsetValue(node, Property::Bottom, Property::BottomPercent, length, LengthAxis::Vertical, source);
		return true;
	}
	if (declaration == CssDeclarationId::Left) {
		setCompiledPositionOffsetValue(node, Property::Left, Property::LeftPercent, length, LengthAxis::Horizontal, source);
		return true;
	}
	return false;
}

bool applyCompiledPositionOffsetValue(NodeHandle node, const CssCompiledValue &compiled, StyleApplicationSource source)
{
	if (compiled.kind != CssCompiledKind::PositionOffset) return false;
	return applyRuntimePositionOffsetValue(node, compiled.declaration, compiled.lengths[0], source);
}

bool applyCompiledBoxValue(NodeHandle node, const CssCompiledValue &compiled, StyleApplicationSource source)
{
	if (!node || compiled.kind != CssCompiledKind::Box) return false;
	if (compiled.declaration == CssDeclarationId::BorderWidth) return applyBorderWidthBox(node, compiled, source);
	const int nodeId = node.id();
	const BoxLengths box{
	    resolveCompiledLengthForNode(compiled.lengths[0], nodeId, LengthAxis::Vertical),
	    resolveCompiledLengthForNode(compiled.lengths[1], nodeId, LengthAxis::Horizontal),
	    resolveCompiledLengthForNode(compiled.lengths[2], nodeId, LengthAxis::Vertical),
	    resolveCompiledLengthForNode(compiled.lengths[3], nodeId, LengthAxis::Horizontal)};
	if (compiled.declaration == CssDeclarationId::Padding || compiled.declaration == CssDeclarationId::Margin) {
		for (int side = 0; side < 4; ++side)
			setBoxLengthValue(node, compiled.declaration == CssDeclarationId::Padding, side, compiled.lengths[side], source);
		return true;
	}
	if (compiled.declaration == CssDeclarationId::Inset) {
		setStyleValue(node, Property::Top, box.top, source);
		setStyleValue(node, Property::Right, box.right, source);
		setStyleValue(node, Property::Bottom, box.bottom, source);
		setStyleValue(node, Property::Left, box.left, source);
		return true;
	}
	return false;
}

bool applyRuntimeBackgroundSizeValue(NodeHandle node,
                                     const CssLengthSpec &stepXLength,
                                     const CssLengthSpec &stepYLength)
{
	if (!node) return false;
	const int nodeId = node.id();
	auto &state = treeState();
	if (nodeId < 0 || nodeId >= state.nodeCount) return true;
	Node &target = state.nodes[nodeId];
	if (rstyle(target.computedStyle()).bg_grid_axes == 0) return true;
	const int stepX = resolveCompiledLengthForNode(stepXLength, nodeId, LengthAxis::Horizontal);
	const int stepY = resolveCompiledLengthForNode(stepYLength, nodeId, LengthAxis::Vertical);
	RareStyle &rs = rstyleMut(target.mutableStyle());
#if GEA_EMBEDDED_RENDERER_LINEAR_GRADIENTS || GEA_EMBEDDED_RENDERER_RADIAL_GRADIENTS
	if (stepX > 0) rs.bg_grid_step_x = static_cast<std::uint16_t>(std::min(stepX, 65535));
	if (stepY > 0) rs.bg_grid_step_y = static_cast<std::uint16_t>(std::min(stepY, 65535));
#endif
	markNodeDisplayCommandsDirtyForStyleApply(nodeId);
	return true;
}

bool applyCompiledBackgroundSizeValue(NodeHandle node, const CssCompiledValue &compiled)
{
	if (compiled.kind != CssCompiledKind::BackgroundSize) return false;
	return applyRuntimeBackgroundSizeValue(node, compiled.lengths[0], compiled.lengths[1]);
}

bool applyRuntimeBorderShorthandValue(NodeHandle node,
                                      const CssLengthSpec &width,
                                      int color,
                                      int alpha,
                                      int relief,
                                      StyleApplicationSource source)
{
	if (!node) return false;
	const int nodeId = node.id();
	auto &state = treeState();
	if (nodeId < 0 || nodeId >= state.nodeCount) return true;
	Node &target = state.nodes[nodeId];
	const int snappedWidth = resolveBorderWidth(width, nodeId);
	if (snappedWidth < 0) return true;
	setUniformBorderWidth(node, snappedWidth, source);
	if (source == StyleApplicationSource::Inline && width.unit == CssLengthUnit::Px)
		ensureRareData(node.id()).inlineStyles.setCssPixels(Property::BorderWidth, width.value);
	for (int side = 0; side < 4; ++side)
		setStyleValue(node, static_cast<Property>(static_cast<int>(Property::BorderTopRelief) + side), relief, source);
	if (alpha >= 0) {
		setStyleValue(node, Property::BorderColor, color, source);
#if GEA_CSS_BORDER_ALPHA
		setStyleValue(node, Property::BorderAlpha, alpha, source);
#endif
		markNodeDisplayCommandsDirtyForStyleApply(nodeId);
	} else setStyleValue(node, Property::BorderColorCurrent, 1, source);
	return true;
}

bool applyCompiledBorderShorthandValue(NodeHandle node, const CssCompiledValue &compiled, StyleApplicationSource source)
{
	if (compiled.kind != CssCompiledKind::BorderShorthand) return false;
	return applyRuntimeBorderShorthandValue(node,
	                                       compiled.lengths[0],
	                                       compiled.values[0],
	                                       compiled.aux != 0 ? compiled.values[1] : -1,
	                                       compiled.values[2],
	                                       source);
}

bool applyRuntimeBorderSideShorthandValue(NodeHandle node,
                                          CssDeclarationId declaration,
                                          const CssLengthSpec &width,
                                          int color,
                                          int alpha,
                                          int relief,
                                          StyleApplicationSource source)
{
	if (!node) return false;
	const int side = borderSideForDeclaration(declaration);
	if (side < 0) return false;
	const int nodeId = node.id();
	auto &state = treeState();
	if (nodeId < 0 || nodeId >= state.nodeCount) return true;
	Node &target = state.nodes[nodeId];
	const int snappedWidth = resolveBorderWidth(width, nodeId);
	if (snappedWidth < 0) return true;
	setStyleValue(node, static_cast<Property>(static_cast<int>(Property::BorderTopRelief) + side), relief, source);
	setStyleValue(node,
	              borderSideWidthProperty(side),
	              snappedWidth,
	              source);
	if (alpha >= 0) {
		setStyleValue(node, borderSideColorProperty(side), color, source);
		setStyleValue(node, static_cast<Property>(static_cast<int>(Property::BorderTopAlpha) + side), alpha, source);
		markNodeDisplayCommandsDirtyForStyleApply(nodeId);
	} else setStyleValue(node, static_cast<Property>(static_cast<int>(Property::BorderTopColorCurrent) + side), 1, source);
	return true;
}

bool applyCompiledBorderSideShorthandValue(NodeHandle node, const CssCompiledValue &compiled, StyleApplicationSource source)
{
	if (compiled.kind != CssCompiledKind::BorderSideShorthand) return false;
	return applyRuntimeBorderSideShorthandValue(node,
	                                           compiled.declaration,
	                                           compiled.lengths[0],
	                                           compiled.values[0],
	                                           compiled.aux != 0 ? compiled.values[1] : -1,
	                                           compiled.values[2],
	                                           source);
}

bool applyCompiledBorderRadiusValue(NodeHandle node, const CssCompiledValue &compiled, StyleApplicationSource source)
{
	if (!node || compiled.kind != CssCompiledKind::BorderRadius) return false;
	if (compiled.declaration == CssDeclarationId::BorderRadius) {
		for (int corner = 0; corner < GEA_CSS_RADIUS_COUNT; ++corner)
			setCompiledBorderRadiusCornerValue(node, corner, compiled.lengths[corner], source);
		return true;
	}
	if (compiled.declaration == CssDeclarationId::BorderTopLeftRadius) {
		setCompiledBorderRadiusCornerValue(node, 0, compiled.lengths[0], source);
		return true;
	}
	if (compiled.declaration == CssDeclarationId::BorderTopRightRadius) {
		setCompiledBorderRadiusCornerValue(node, 1, compiled.lengths[0], source);
		return true;
	}
	if (compiled.declaration == CssDeclarationId::BorderBottomRightRadius) {
		setCompiledBorderRadiusCornerValue(node, 2, compiled.lengths[0], source);
		return true;
	}
	if (compiled.declaration == CssDeclarationId::BorderBottomLeftRadius) {
		setCompiledBorderRadiusCornerValue(node, 3, compiled.lengths[0], source);
		return true;
	}
	return false;
}

bool applyRuntimeFilterBlurValue(NodeHandle node,
                                 std::uint8_t hasRadius,
                                 const CssLengthSpec &length,
                                 StyleApplicationSource source)
{
	if (!node) return false;
	const int nodeId = node.id();
	int radius = hasRadius == 0 ? 0 : resolveCompiledLengthForNode(length, nodeId, LengthAxis::None);
	if (radius < 0) radius = 0;
	if (radius > 64) radius = 64;
	setStyleValue(node, Property::FilterPresent, hasRadius != 0, source);
	setStyleValue(node, Property::FilterBlur, radius, source);
	return true;
}

bool applyCompiledFilterBlurValue(NodeHandle node, const CssCompiledValue &compiled, StyleApplicationSource source)
{
	if (compiled.kind != CssCompiledKind::FilterBlur) return false;
	return applyRuntimeFilterBlurValue(node, compiled.aux, compiled.lengths[0], source);
}

bool applyCompiledBoxShadowValue(NodeHandle node, const CssCompiledValue &compiled, StyleApplicationSource source)
{
	if (!node || compiled.kind != CssCompiledKind::BoxShadow) return false;
	const int nodeId = node.id();
	if (compiled.aux == 0 || compiled.values[1] == 0) {
		setStyleValue(node, Property::BoxShadowInset, 0, source);
		setStyleValue(node, Property::BoxShadowOffsetX, 0, source);
		setStyleValue(node, Property::BoxShadowOffsetY, 0, source);
		setStyleValue(node, Property::BoxShadowBlur, 0, source);
		setStyleValue(node, Property::BoxShadowSpread, 0, source);
		setStyleValue(node, Property::BoxShadowColor, 0, source);
		setStyleValue(node, Property::BoxShadowAlpha, 0, source);
		return true;
	}
	int blur = resolveCompiledLengthForNode(compiled.lengths[2], nodeId, LengthAxis::None);
	if (blur < 0) blur = 0;
	if (blur > 96) blur = 96;
	setStyleValue(node,
	              Property::BoxShadowOffsetX,
	              resolveCompiledLengthForNode(compiled.lengths[0], nodeId, LengthAxis::Horizontal),
	              source);
	setStyleValue(node,
	              Property::BoxShadowOffsetY,
	              resolveCompiledLengthForNode(compiled.lengths[1], nodeId, LengthAxis::Vertical),
	              source);
	setStyleValue(node, Property::BoxShadowBlur, blur, source);
	setStyleValue(node,
	              Property::BoxShadowSpread,
	              resolveCompiledLengthForNode(compiled.lengths[3], nodeId, LengthAxis::None),
	              source);
	setStyleValue(node, Property::BoxShadowColor, compiled.values[0], source);
	setStyleValue(node, Property::BoxShadowAlpha, compiled.values[1], source);
	setStyleValue(node, Property::BoxShadowInset, compiled.aux == 1 ? 1 : 0, source);
	return true;
}

bool applyRuntimeLineHeightValue(NodeHandle node,
                                 std::uint8_t kind,
                                 const CssLengthSpec &length,
                                 StyleApplicationSource source)
{
	if (!node) return false;
	const int nodeId = node.id();
	if (kind == 0) {
		setStyleValue(node, Property::LineHeight, 0, source);
		return true;
	}
	if (kind == 1) {
		if (!std::isfinite(length.value) || length.value < 0) return false;
		int bits = 0; if (length.value != 0) std::memcpy(&bits, &length.value, sizeof(bits));
		setStyleValue(node, Property::LineHeightMultiplier, bits, source);
		return true;
	}
	if (kind == 2) {
		// Percentages compute to a length, but authored inline percentages must
		// be reevaluated when this element's font changes before inheritance.
		const int expression = deferredLengthExpression(CssLengthSpec{length.value / 100.0f, CssLengthUnit::Em});
		if (expression >= 0) setStyleValue(node, Property::LineHeightExpression, expression, source);
		return true;
	}
	if (kind == 3) {
		if (length.unit == CssLengthUnit::Expression || lengthDependsOnFont(length, nodeId)) {
			const int expression = deferredLengthExpression(length);
			if (expression >= 0) setStyleValue(node, Property::LineHeightExpression, expression, source);
			return true;
		}
		setStyleValue(node,
		              Property::LineHeight,
		              storedLineHeight(resolveCompiledLengthForNode(length, nodeId, LengthAxis::Vertical)),
		              source);
		return true;
	}
	return false;
}

bool applyCompiledLineHeightValue(NodeHandle node, const CssCompiledValue &compiled, StyleApplicationSource source)
{
	if (compiled.kind != CssCompiledKind::LineHeight) return false;
	return applyRuntimeLineHeightValue(node, compiled.aux, compiled.lengths[0], source);
}

bool applyCompiledCssValueWithSource(NodeHandle node, const CssCompiledValue &compiled, StyleApplicationSource source)
{
	if (!node) return true;
	const int nodeId = node.id();
	switch (compiled.kind) {
#if !GEA_CSS_GRID
	case CssCompiledKind::GridTemplate: return false;
#endif
	case CssCompiledKind::Noop:
		return true;
		case CssCompiledKind::DirectProperty: {
			const int propertyIndex = compiled.values[0];
			if (propertyIndex < 0 || propertyIndex >= static_cast<int>(Property::Count)) return false;
			setStyleValue(node, static_cast<Property>(propertyIndex), compiled.values[1], source);
			return true;
		}
		case CssCompiledKind::DirectPropertyGroup: {
			int count = compiled.aux;
			if (count < 0) count = 0;
			if (count > kDirectPropertyGroupCapacity) count = kDirectPropertyGroupCapacity;
			for (int i = 0; i < count; ++i) {
				const int propertyIndex = compiled.values[i * 2];
				if (propertyIndex < 0 || propertyIndex >= static_cast<int>(Property::Count)) return false;
				setStyleValue(node, static_cast<Property>(propertyIndex), compiled.values[1 + i * 2], source);
			}
			return true;
		}
		case CssCompiledKind::Keyword:
		switch (compiled.declaration) {
		case CssDeclarationId::Display: setStyleValue(node, Property::Display, compiled.values[0], source); return true;
		case CssDeclarationId::ObjectFit: setStyleValue(node, Property::ImageFit, compiled.values[0], source); return true;
		case CssDeclarationId::FlexDirection: setStyleValue(node, Property::FlexDirection, compiled.values[0], source); return true;
		case CssDeclarationId::FlexWrap: setStyleValue(node, Property::FlexWrap, compiled.values[0], source); return true;
		case CssDeclarationId::JustifyContent: setStyleValue(node, Property::JustifyContent, compiled.values[0], source); return true;
		case CssDeclarationId::AlignItems: setStyleValue(node, Property::AlignItems, compiled.values[0], source); return true;
		case CssDeclarationId::JustifyItems: setStyleValue(node, Property::JustifyItems, compiled.values[0], source); return true;
		case CssDeclarationId::AlignContent: setStyleValue(node, Property::AlignContent, compiled.values[0], source); return true;
		case CssDeclarationId::JustifySelf: setStyleValue(node, Property::JustifySelf, compiled.values[0], source); return true;
#if GEA_CSS_GRID
		case CssDeclarationId::GridRowStart: setStyleValue(node, Property::GridRowStart, compiled.values[0], source); return true;
		case CssDeclarationId::GridColumnStart: setStyleValue(node, Property::GridColumnStart, compiled.values[0], source); return true;
		case CssDeclarationId::GridRowEnd: setStyleValue(node, Property::GridRowEnd, compiled.values[0], source); return true;
		case CssDeclarationId::GridColumnEnd: setStyleValue(node, Property::GridColumnEnd, compiled.values[0], source); return true;
#endif
		case CssDeclarationId::AlignSelf: setStyleValue(node, Property::AlignSelf, compiled.values[0], source); return true;
		case CssDeclarationId::Position: setStyleValue(node, Property::Position, compiled.values[0], source); return true;
		case CssDeclarationId::TextAlign: setStyleValue(node, Property::TextAlign, compiled.values[0], source); return true;
		case CssDeclarationId::TextAlignLast: setStyleValue(node, Property::TextAlignLast, compiled.values[0], source); return true;
		case CssDeclarationId::TextWrap:
		case CssDeclarationId::TextWrapStyle: setStyleValue(node, Property::TextWrapStyle, compiled.values[0], source); return true;
		case CssDeclarationId::VerticalAlign: setStyleValue(node, Property::VerticalAlign, compiled.values[0], source); return true;
		case CssDeclarationId::TextDecoration: setStyleValue(node, Property::TextDecoration, compiled.values[0], source); return true;
		case CssDeclarationId::TextTransform: setStyleValue(node, Property::TextTransform, compiled.values[0], source); return true;
		case CssDeclarationId::WhiteSpace: setStyleValue(node, Property::WhiteSpace, compiled.values[0], source); return true;
		case CssDeclarationId::TextOverflow: setStyleValue(node, Property::TextOverflow, compiled.values[0], source); return true;
#if GEA_CSS_TRANSFORMS
		case CssDeclarationId::TransformStyle: setStyleValue(node, Property::TransformStyle, compiled.values[0], source); return true;
#endif
		case CssDeclarationId::Visibility: setStyleValue(node, Property::Visibility, compiled.values[0], source); return true;
		case CssDeclarationId::BackfaceVisibility: setStyleValue(node, Property::Backface, compiled.values[0], source); return true;
		case CssDeclarationId::PointerEvents: setStyleValue(node, Property::PointerEvents, compiled.values[0], source); return true;
		case CssDeclarationId::Overflow: setStyleValue(node, Property::Overflow, compiled.values[0], source); return true;
		case CssDeclarationId::OverflowX: setStyleValue(node, Property::OverflowX, compiled.values[0], source); return true;
		case CssDeclarationId::OverflowY: setStyleValue(node, Property::OverflowY, compiled.values[0], source); return true;
		case CssDeclarationId::FontFamily: setStyleValue(node, Property::FontId, compiled.values[0], source); return true;
		case CssDeclarationId::FontStretch: setStyleValue(node, Property::FontStretch, compiled.values[0], source); return true;
		case CssDeclarationId::FontWeight: setStyleValue(node, Property::FontWeight, compiled.values[0], source); return true;
		default: return false;
		}
	case CssCompiledKind::Opacity:
		setStyleValue(node, Property::Opacity, compiled.values[0], source);
		return true;
	case CssCompiledKind::Number:
		if (compiled.declaration == CssDeclarationId::ZIndex) {
			setStyleValue(node, Property::ZIndex, compiled.values[0], source);
			return true;
		}
		if (compiled.declaration == CssDeclarationId::FlexGrow) {
			setStyleValue(node, Property::Flex, compiled.values[0], source);
			return true;
		}
		if (compiled.declaration == CssDeclarationId::FlexShrink) {
			setStyleValue(node, Property::FlexShrink, compiled.values[0], source);
			return true;
		}
		if (compiled.declaration == CssDeclarationId::FontWeight) {
			setStyleValue(node, Property::FontWeight, compiled.values[0], source);
			return true;
		}
		return false;
	case CssCompiledKind::Flex:
		return applyCompiledFlexValue(node, compiled, source);
	case CssCompiledKind::FlexBasis:
		return applyCompiledFlexBasisValue(node, compiled, source);
	case CssCompiledKind::Length:
		return applyCompiledLengthValue(node, compiled, source);
	case CssCompiledKind::Size:
		return applyCompiledSizeValue(node, compiled, source);
	case CssCompiledKind::PositionOffset:
		return applyCompiledPositionOffsetValue(node, compiled, source);
	case CssCompiledKind::Box:
		return applyCompiledBoxValue(node, compiled, source);
	case CssCompiledKind::Color:
		return applyCompiledColorValue(node,
		                               compiled.declaration,
		                               compiled.values[0],
		                               compiled.values[1],
		                               compiled.values[2],
		                               source);
	case CssCompiledKind::ColorVar: {
		const CssAtomId atom = static_cast<CssAtomId>(compiled.values[0]);
		if (const NodeCustomProperty *entry = lookupCustomPropertyEntry(nodeId, atom)) {
			CachedCssColor color;
			if (entry->hasColor()) {
				color.styleColor = entry->colorStyle;
				color.nativeColor = entry->colorNative;
				color.alpha = entry->colorAlpha;
				color.valid = true;
			} else {
				color = cachedCssColorForValue(*entry->value);
			}
			if (color.valid)
				return applyCompiledColorValue(node,
				                               compiled.declaration,
				                               color.styleColor,
				                               color.nativeColor,
				                               color.alpha,
				                               source);
			return false;
		}
		if (compiled.aux == 0) return false;
		return applyCompiledColorValue(node,
		                               compiled.declaration,
		                               compiled.values[1],
		                               compiled.values[2],
		                               compiled.values[3],
		                               source);
	}
	case CssCompiledKind::Rotate: {
		const IndividualRotation rotation{compiled.values[0], compiled.values[1], compiled.values[2], compiled.values[3]};
		setIndividualRotation(node, rotation, compiled.aux, source); return true;
	}
	case CssCompiledKind::Scale: {
		const int scale[3] = {compiled.values[0], compiled.values[1], compiled.values[2]};
		setIndividualScale(node, scale, compiled.aux, source); return true;
	}
	case CssCompiledKind::OriginPair:
		if (compiled.declaration == CssDeclarationId::TransformOrigin) {
			setStyleValue(node, Property::TransformOriginX, compiled.values[0], source);
			setStyleValue(node, Property::TransformOriginY, compiled.values[1], source);
			return true;
		}
		if (compiled.declaration == CssDeclarationId::PerspectiveOrigin) {
			setStyleValue(node, Property::PerspectiveOriginX, compiled.values[0], source);
			setStyleValue(node, Property::PerspectiveOriginY, compiled.values[1], source);
			return true;
		}
		return false;
	case CssCompiledKind::Transform: {
		const TransformComponents transform = transformFromCompiled(compiled, nodeId);
		if (compiled.declaration == CssDeclarationId::Translate) { setIndividualTranslation(node, transform, source); return true; }
		if (!applyTransformComponentsFast(node, transform, source))
			setTransformComponents(node, transform, source);
		return true;
	}
	case CssCompiledKind::Background: {
		const CssCompiledBackground *background = compiledCssBackgroundForHandle(static_cast<std::uint16_t>(compiled.values[0]));
		return background ? applyCompiledBackgroundValue(node, compiled.values[0], compiled.declaration, source) : false;
	}
	case CssCompiledKind::BackgroundSize:
		return applyCompiledBackgroundSizeValue(node, compiled);
	case CssCompiledKind::BorderShorthand:
		return applyCompiledBorderShorthandValue(node, compiled, source);
	case CssCompiledKind::BorderSideShorthand:
		return applyCompiledBorderSideShorthandValue(node, compiled, source);
	case CssCompiledKind::BorderRadius:
		return applyCompiledBorderRadiusValue(node, compiled, source);
	case CssCompiledKind::FilterBlur:
		return applyCompiledFilterBlurValue(node, compiled, source);
	case CssCompiledKind::BoxShadow:
		return applyCompiledBoxShadowValue(node, compiled, source);
#if GEA_CSS_GRID
	case CssCompiledKind::GridTemplate: {
		const CssCompiledGridTemplate *grid =
		    compiledCssGridTemplateForHandle(static_cast<std::uint16_t>(compiled.values[0]));
		if (!grid) return false;
		if (compiled.declaration == CssDeclarationId::GridTemplateColumns) {
			applyCompiledGridTemplateValue(node, *grid, true);
			return true;
		}
		if (compiled.declaration == CssDeclarationId::GridTemplateRows) {
			applyCompiledGridTemplateValue(node, *grid, false);
			return true;
		}
		return false;
	}
#endif
	case CssCompiledKind::LineHeight:
		return applyCompiledLineHeightValue(node, compiled, source);
	case CssCompiledKind::None:
		return false;
	}
	return false;
}

struct InlineCompiledStyleCacheEntry {
	CssDeclarationId declaration = CssDeclarationId::Unknown;
	std::uint16_t compiledValue = kNoCompiledCssValue;
	bool valid = false;
	bool compileAttempted = false;
	std::string value;
};

#if GEA_INLINE_COMPILED_STYLE_CACHE_ENTRIES > 0
InlineCompiledStyleCacheEntry g_inlineCompiledStyleCache[kInlineCompiledStyleCacheEntries];
int g_inlineCompiledStyleCacheNext = 0;
#endif

void clearInlineCompiledStyleCache()
{
#if GEA_INLINE_COMPILED_STYLE_CACHE_ENTRIES > 0
	for (InlineCompiledStyleCacheEntry &entry : g_inlineCompiledStyleCache)
		entry = InlineCompiledStyleCacheEntry{};
	g_inlineCompiledStyleCacheNext = 0;
#endif
}

const CssCompiledValue *inlineCompiledStyleValueFor(CssDeclarationId declaration, const std::string &value)
{
#if GEA_INLINE_COMPILED_STYLE_CACHE_ENTRIES <= 0
	(void)declaration;
	(void)value;
	return nullptr;
#else
	if (static_cast<std::uint32_t>(GEA_COMPILED_CSS_VALUE_MASK) == 0u) return nullptr;
	if (declaration == CssDeclarationId::Unknown || declaration == CssDeclarationId::Custom || value.empty())
		return nullptr;

	for (InlineCompiledStyleCacheEntry &entry : g_inlineCompiledStyleCache) {
		if (!entry.valid || entry.declaration != declaration || entry.value != value) continue;
		if (entry.compiledValue != kNoCompiledCssValue)
			return compiledCssValueForHandle(entry.compiledValue);
		if (entry.compileAttempted) return nullptr;
		entry.compileAttempted = true;
		entry.compiledValue = compileCssValue(declaration, CssText::view(value));
		return compiledCssValueForHandle(entry.compiledValue);
	}

	int slot = -1;
	for (int i = 0; i < kInlineCompiledStyleCacheEntries; ++i) {
		if (g_inlineCompiledStyleCache[i].valid) continue;
		slot = i;
		break;
	}
	if (slot < 0) {
		for (int offset = 0; offset < kInlineCompiledStyleCacheEntries; ++offset) {
			const int candidate = (g_inlineCompiledStyleCacheNext + offset) % kInlineCompiledStyleCacheEntries;
			if (g_inlineCompiledStyleCache[candidate].compiledValue != kNoCompiledCssValue) continue;
			slot = candidate;
			g_inlineCompiledStyleCacheNext = (candidate + 1) % kInlineCompiledStyleCacheEntries;
			break;
		}
	}
	if (slot < 0) return nullptr;
	InlineCompiledStyleCacheEntry &entry = g_inlineCompiledStyleCache[slot];
	entry = InlineCompiledStyleCacheEntry{};
	entry.valid = true;
	entry.declaration = declaration;
	entry.value = value;
	return nullptr;
#endif
}

// Unitless integers use rawNumber, exactly as parseLengthForNode does.
// Units, fractions, expressions and values outside this exact range retain
// the general parser (including px device-pixel-ratio conversion).
bool applyIntegerPosition(NodeHandle node, CssDeclarationId declaration,
                          const std::string &text, StyleApplicationSource source)
{
	Property property;
	switch (declaration) {
	case CssDeclarationId::Top: property = Property::Top; break;
	case CssDeclarationId::Right: property = Property::Right; break;
	case CssDeclarationId::Bottom: property = Property::Bottom; break;
	case CssDeclarationId::Left: property = Property::Left; break;
	default: return false;
	}
	if (text.empty()) return false;
	std::size_t index = (text[0] == '-' || text[0] == '+') ? 1 : 0;
	if (index == text.size()) return false;
	int value = 0;
	for (; index < text.size(); ++index) {
		const unsigned digit = static_cast<unsigned char>(text[index]) - '0';
		if (digit > 9) return false;
		value = value * 10 + static_cast<int>(digit);
		if (value > 32767) return false;
	}
#if GEA_EMBEDDED_UI_REFRESH_PERF
	refreshPerfStatsMutable().treeIntegerPositionFastCalls++;
#endif
	setStyleValue(node, property, rawNumber(text[0] == '-' ? -value : value), source);
	return true;
}

void applyPropertyWithSource(NodeHandle node,
                             CssDeclarationId declaration,
                             const std::string &rawValue,
                             StyleApplicationSource source)
{
	if (!node) return;
	const int nodeId = node.id();
	if (declaration == CssDeclarationId::Unknown) return;
	if (applyIntegerPosition(node, declaration, rawValue, source)) return;
#if GEA_CSS_GRID
	if (source == StyleApplicationSource::Inline &&
	    (declaration == CssDeclarationId::GridTemplateColumns || declaration == CssDeclarationId::GridTemplateRows ||
	     declaration == CssDeclarationId::Grid || declaration == CssDeclarationId::GridTemplate)) {
		const std::string resolved = resolveCssVarsForNode(rawValue, nodeId);
		const bool shorthand = declaration == CssDeclarationId::Grid || declaration == CssDeclarationId::GridTemplate;
		std::string rows, columns;
		CssCompiledGridTemplate parsed;
		if (shorthand ? !splitGridTemplate(resolved, rows, columns) : !parseGridTemplateSpec(resolved, parsed)) return;
		auto &rare = ensureRareData(nodeId);
		const int mask = shorthand ? 3 : declaration == CssDeclarationId::GridTemplateRows ? 2 : 1;
		for (int axis = 0; axis < 2; ++axis)
			if (mask & (1 << axis)) rare.inlineGridTemplates[axis] = internCssAtom(rawValue);
		rare.inlineGridShorthandMask = (rare.inlineGridShorthandMask & ~mask) | (shorthand ? mask : 0);
	}
#endif
	if (declaration == CssDeclarationId::FlexBasis && rawValue.find("var(") != std::string::npos) {
		if (const CssLengthSpec *length = cachedCompiledCssLengthSpec(rawValue)) {
			setFlexBasisValue(node, true, *length, source);
			return;
		}
	}
	if (rawValue.find("var(") != std::string::npos &&
	    ((declaration >= CssDeclarationId::MarginTop && declaration <= CssDeclarationId::MarginLeft) ||
	     (declaration >= CssDeclarationId::PaddingTop && declaration <= CssDeclarationId::PaddingLeft))) {
		// A length-valued longhand can retain var() as an expression instead
		// of permanently replacing it with today's fallback before parsing.
		if (const CssLengthSpec *length = cachedCompiledCssLengthSpec(rawValue)) {
			const bool padding = declaration >= CssDeclarationId::PaddingTop && declaration <= CssDeclarationId::PaddingLeft;
			const int side = static_cast<int>(declaration) - static_cast<int>(padding ? CssDeclarationId::PaddingTop : CssDeclarationId::MarginTop);
			setBoxLengthValue(node, padding, side, *length, source);
			return;
		}
	}
#if GEA_RECPROF
	g_profApplyCalls++;
	const int64_t _vt = recNow();
#endif
	const bool directValue = rawValue.find("var(") == std::string::npos && isTrimmedCssValue(rawValue);
	// A whole-value var() compiles like the same declaration in a rule, so it
	// reads a static custom color's native value; that entry has no text to
	// substitute. Anything the compiled form cannot apply falls back below.
	if (!directValue && isTrimmedCssValue(rawValue) && rawValue.rfind("var(", 0) == 0 && rawValue.back() == ')' &&
	    (declaration == CssDeclarationId::Color || declaration == CssDeclarationId::BackgroundColor ||
	     declaration == CssDeclarationId::Background || declaration == CssDeclarationId::ActiveBackgroundColor ||
	     declaration == CssDeclarationId::BorderColor || declaration == CssDeclarationId::BorderTopColor ||
	     declaration == CssDeclarationId::BorderRightColor || declaration == CssDeclarationId::BorderBottomColor ||
	     declaration == CssDeclarationId::BorderLeftColor)) {
		CssCompiledValue colorVar;
		colorVar.declaration = declaration;
		if (compileColorVarValue(rawValue, colorVar)) {
			colorVar.kind = CssCompiledKind::ColorVar;
			if (applyCompiledCssValueWithSource(node, colorVar, source)) return;
		}
	}
	const CssCompiledValue *compiledValue = directValue
	    ? inlineCompiledStyleValueFor(declaration, rawValue)
	    : nullptr;
	std::string resolvedValue;
	if (!directValue)
		resolvedValue = resolveCssVarsForNode(rawValue, nodeId);
#if GEA_RECPROF
	g_profVarUs += recNow() - _vt;
	const int64_t _bt = recNow();
	struct BodyTimer { int64_t s; ~BodyTimer() { g_profBodyUs += recNow() - s; } } _bodyTimer{_bt};
#endif
	if (directValue && compiledValue && applyCompiledCssValueWithSource(node, *compiledValue, source)) return;
	const std::string &value = directValue ? rawValue : resolvedValue;
	(void)applyKnownResolvedPropertyWithSource(node, declaration, value, source);
}

void applyPropertyWithSource(NodeHandle node, const char *property, const std::string &rawValue, StyleApplicationSource source)
{
	if (!node || !property) return;
	const CssDeclarationId declaration = classifyDeclaration(property);
	if (declaration == CssDeclarationId::Custom) {
		auto &rare = ensureRareData(node.id());
		const CssAtomId name = internCssAtom(property);
		if (source == StyleApplicationSource::Inline) {
			setCustomPropertyValue(rare.inlineCustomProperties, name, rawValue);
			recomputeSubtreeClassStyles(node.id());
		} else {
			setCustomPropertyValue(rare.customProperties, name, rawValue);
		}
		return;
	}
	applyPropertyWithSource(node, declaration, rawValue, source);
}

void applyPropertyWithSource(NodeHandle node, const std::string &property, const std::string &rawValue, StyleApplicationSource source)
{
	applyPropertyWithSource(node, property.c_str(), rawValue, source);
}

void applyRulePropertyWithCompiledValue(NodeHandle node,
                                        const CssRule &rule,
                                        const CssCompiledValue *compiled,
                                        StyleApplicationSource source)
{
	if (!node) return;
	const int nodeId = node.id();
	if (rule.declaration == CssDeclarationId::Custom) {
		if (const NodeRareData *rare = rareDataFor(nodeId))
			if (rare->inlineCustomProperties.getEntry(rule.propertyAtom)) return;
		setCustomPropertyRuleValue(ensureRareData(nodeId).customProperties,
		                           rule.propertyAtom,
		                           cssRuleTextForHandle(rule.valueText),
		                           nodeId,
		                           rule.compiledValue);
		return;
	}
#if GEA_RECPROF
	g_profApplyCalls++;
	const int64_t _vt = recNow();
#endif
	if (compiled) {
		if (applyCompiledCssValueWithSource(node, *compiled, source)) return;
		if (rule.valueText == kNoCssRuleText) return;
	}
	const CssText &rawValue = cssRuleTextForHandle(rule.valueText);
	const std::string value = resolveCssVarsForNode(rawValue, nodeId);
#if GEA_RECPROF
	g_profVarUs += recNow() - _vt;
	const int64_t _bt = recNow();
	struct BodyTimer { int64_t s; ~BodyTimer() { g_profBodyUs += recNow() - s; } } _bodyTimer{_bt};
#endif
	const CssDeclarationId declaration = rule.logical ? flowRelativeDeclaration(nodeId, rule.declaration) : rule.declaration;
	if (applyKnownResolvedPropertyWithSource(node, declaration, value, source)) return;
	applyPropertyWithSource(node,
	                        cssRuleTextForHandle(rule.propertyText).str(),
	                        rawValue.str(),
	                        source);
}

void applyRulePropertyWithSource(NodeHandle node, const CssRule &rule, StyleApplicationSource source)
{
	applyRulePropertyWithCompiledValue(node, rule, compiledCssValueForHandle(rule.compiledValue), source);
}

bool removeInlineStyleProperties(int node, std::initializer_list<Property> properties)
{
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return false;
	bool changed = false;
	if (NodeRareData *rd = rareDataFor(node)) {
		bool removedBackgroundPaint = false;
		for (const Property property : properties) {
			const bool removed = rd->inlineStyles.remove(property);
			changed = removed || changed;
			removedBackgroundPaint |= removed && (property == Property::BackgroundColor || property == Property::BackgroundImage);
		}
		// HasBackground accompanies color/image declarations. Once the last
		// inline paint is removed, its flag must also fall back to the cascade.
		if (removedBackgroundPaint) {
			bool hasInlinePaint = false;
			for (std::size_t i = 0; i < rd->inlineStyles.size(); ++i) {
				const auto &entry = rd->inlineStyles.at(i);
				hasInlinePaint |= entry.property == Property::BackgroundColor ||
				    (entry.property == Property::BackgroundImage && entry.value >= 0);
			}
			if (!hasInlinePaint) changed = rd->inlineStyles.remove(Property::HasBackground) || changed;
		}
	}
	if (changed) recomputeSubtreeClassStyles(node);
	return changed;
}

bool removeInlineStyleProperty(NodeHandle node, const std::string &property)
{
	if (!node) return false;
	if (const char *physical = physicalLogicalLonghand(property.c_str())) return removeInlineStyleProperty(node, physical);
	if (const LogicalPair *pair = logicalPairFor(property.c_str())) {
		const auto &names = [](StyleDeclaration side) {
			static const std::pair<StyleDeclaration, const char *> table[] = {
				{StyleDeclaration::MarginLeft, "margin-left"}, {StyleDeclaration::MarginRight, "margin-right"},
				{StyleDeclaration::MarginTop, "margin-top"}, {StyleDeclaration::MarginBottom, "margin-bottom"},
				{StyleDeclaration::PaddingLeft, "padding-left"}, {StyleDeclaration::PaddingRight, "padding-right"},
				{StyleDeclaration::PaddingTop, "padding-top"}, {StyleDeclaration::PaddingBottom, "padding-bottom"},
				{StyleDeclaration::Left, "left"}, {StyleDeclaration::Right, "right"}, {StyleDeclaration::Top, "top"}, {StyleDeclaration::Bottom, "bottom"},
				{StyleDeclaration::BorderLeft, "border-left"}, {StyleDeclaration::BorderRight, "border-right"},
				{StyleDeclaration::BorderTop, "border-top"}, {StyleDeclaration::BorderBottom, "border-bottom"},
				{StyleDeclaration::BorderLeftWidth, "border-left-width"}, {StyleDeclaration::BorderRightWidth, "border-right-width"},
				{StyleDeclaration::BorderTopWidth, "border-top-width"}, {StyleDeclaration::BorderBottomWidth, "border-bottom-width"},
				{StyleDeclaration::BorderLeftColor, "border-left-color"}, {StyleDeclaration::BorderRightColor, "border-right-color"},
				{StyleDeclaration::BorderTopColor, "border-top-color"}, {StyleDeclaration::BorderBottomColor, "border-bottom-color"},
				{StyleDeclaration::BorderLeftStyle, "border-left-style"}, {StyleDeclaration::BorderRightStyle, "border-right-style"},
				{StyleDeclaration::BorderTopStyle, "border-top-style"}, {StyleDeclaration::BorderBottomStyle, "border-bottom-style"},
			};
			for (const auto &entry : table) if (entry.first == side) return entry.second;
			return "";
		};
		const bool first = removeInlineStyleProperty(node, names(pair->first));
		return removeInlineStyleProperty(node, names(pair->second)) || first;
	}
	if (property.rfind("--", 0) == 0) {
#if GEA_CSS_CUSTOM_PROPERTIES
		NodeRareData *rare = rareDataFor(node.id());
		if (!rare) return false;
		auto &values = rare->inlineCustomProperties.values;
		const CssAtomId name = findCssAtom(property);
		const auto end = std::remove_if(values.begin(), values.end(), [name](const NodeCustomProperty &entry) { return entry.nameId == name; });
		if (end == values.end()) return false;
		values.erase(end, values.end());
		recomputeSubtreeClassStyles(node.id());
		return true;
#else
		return false;
#endif
	}
	const int id = node.id();
#if GEA_CSS_GRID
	if (property == "grid" || property == "grid-template") {
		NodeRareData *rare = rareDataFor(id);
		if (!rare || (rare->inlineGridTemplates[0] == kInvalidCssAtom && rare->inlineGridTemplates[1] == kInvalidCssAtom)) return false;
		rare->inlineGridTemplates[0] = rare->inlineGridTemplates[1] = kInvalidCssAtom;
		rare->inlineGridShorthandMask = 0;
		recomputeSubtreeClassStyles(id);
		return true;
	}
#endif
#if GEA_CSS_GRID
	if (property == "grid-template-columns" || property == "grid-template-rows") {
		NodeRareData *rare = rareDataFor(id);
		const int axis = property == "grid-template-rows" ? 1 : 0;
		if (!rare || rare->inlineGridTemplates[axis] == kInvalidCssAtom) return false;
		rare->inlineGridTemplates[axis] = kInvalidCssAtom;
		rare->inlineGridShorthandMask &= ~(1 << axis);
		recomputeSubtreeClassStyles(id);
		return true;
	}
#endif
	if (property == "font") return removeInlineStyleProperties(id, {Property::FontId, Property::FontSize, Property::FontWeight, Property::LineHeight, Property::LineHeightExpression, Property::LineHeightMultiplier});
	if (property == "display") return removeInlineStyleProperties(id, {Property::Display});
	if (property == "contain") return removeInlineStyleProperties(id, {Property::Containment});
	if (property == "aspect-ratio") return removeInlineStyleProperties(id, {Property::AspectRatio});
	if (property == "flex-direction") return removeInlineStyleProperties(id, {Property::FlexDirection});
	if (property == "flex-wrap") return removeInlineStyleProperties(id, {Property::FlexWrap});
	if (property == "flex-line-count") return removeInlineStyleProperties(id, {Property::FlexLineCount});
	if (property == "justify-content") return removeInlineStyleProperties(id, {Property::JustifyContent});
	if (property == "align-items") return removeInlineStyleProperties(id, {Property::AlignItems});
	if (property == "justify-items") return removeInlineStyleProperties(id, {Property::JustifyItems});
	if (property == "align-content") return removeInlineStyleProperties(id, {Property::AlignContent});
	if (property == "justify-self") return removeInlineStyleProperties(id, {Property::JustifySelf});
	if (property == "grid-row-start") return removeInlineStyleProperties(id, {Property::GridRowStart});
	if (property == "grid-column-start") return removeInlineStyleProperties(id, {Property::GridColumnStart});
	if (property == "grid-row-end") return removeInlineStyleProperties(id, {Property::GridRowEnd});
	if (property == "grid-column-end") return removeInlineStyleProperties(id, {Property::GridColumnEnd});
	if (property == "grid-row") return removeInlineStyleProperties(id, {Property::GridRowStart, Property::GridRowEnd});
	if (property == "grid-column") return removeInlineStyleProperties(id, {Property::GridColumnStart, Property::GridColumnEnd});
	if (property == "grid-area") return removeInlineStyleProperties(id, {Property::GridRowStart, Property::GridColumnStart, Property::GridRowEnd, Property::GridColumnEnd});
	if (property == "align-self") return removeInlineStyleProperties(id, {Property::AlignSelf});
	if (property == "place-items") return removeInlineStyleProperties(id, {Property::AlignItems, Property::JustifyItems});
	if (property == "place-content") return removeInlineStyleProperties(id, {Property::AlignContent, Property::JustifyContent});
	if (property == "place-self") return removeInlineStyleProperties(id, {Property::AlignSelf, Property::JustifySelf});
	if (property == "gap") return removeInlineStyleProperties(id, {Property::Gap, Property::RowGap, Property::ColumnGap, Property::RowGapPercent, Property::ColumnGapPercent});
	if (property == "width") return removeInlineStyleProperties(id, {Property::Width, Property::WidthPercent, Property::WidthExpression});
	if (property == "height") return removeInlineStyleProperties(id, {Property::Height, Property::HeightPercent, Property::HeightExpression});
	if (property == "min-width") return removeInlineStyleProperties(id, {Property::MinWidth});
	if (property == "min-height") return removeInlineStyleProperties(id, {Property::MinHeight});
	if (property == "max-width") return removeInlineStyleProperties(id, {Property::MaxWidth});
	if (property == "max-height") return removeInlineStyleProperties(id, {Property::MaxHeight});
	if (property == "flex") return removeInlineStyleProperties(id, {Property::Flex, Property::FlexShrink, Property::FlexBasis, Property::FlexBasisExpression});
	if (property == "flex-grow") return removeInlineStyleProperties(id, {Property::Flex});
	if (property == "flex-shrink") return removeInlineStyleProperties(id, {Property::FlexShrink});
	if (property == "flex-basis") return removeInlineStyleProperties(id, {Property::FlexBasis, Property::FlexBasisExpression});
	if (property == "padding")
		return removeInlineStyleProperties(id, {Property::PaddingTop, Property::PaddingTopExpression, Property::PaddingRight, Property::PaddingRightExpression, Property::PaddingBottom, Property::PaddingBottomExpression, Property::PaddingLeft, Property::PaddingLeftExpression});
	if (property == "padding-top") return removeInlineStyleProperties(id, {Property::PaddingTop, Property::PaddingTopExpression});
	if (property == "padding-right") return removeInlineStyleProperties(id, {Property::PaddingRight, Property::PaddingRightExpression});
	if (property == "padding-bottom") return removeInlineStyleProperties(id, {Property::PaddingBottom, Property::PaddingBottomExpression});
	if (property == "padding-left") return removeInlineStyleProperties(id, {Property::PaddingLeft, Property::PaddingLeftExpression});
	if (property == "margin")
		return removeInlineStyleProperties(id, {Property::MarginTop, Property::MarginTopExpression, Property::MarginRight, Property::MarginRightExpression, Property::MarginBottom, Property::MarginBottomExpression, Property::MarginLeft, Property::MarginLeftExpression, Property::MarginTopAuto, Property::MarginRightAuto, Property::MarginBottomAuto, Property::MarginLeftAuto});
	if (property == "margin-top") return removeInlineStyleProperties(id, {Property::MarginTop, Property::MarginTopExpression, Property::MarginTopAuto});
	if (property == "margin-right") return removeInlineStyleProperties(id, {Property::MarginRight, Property::MarginRightExpression, Property::MarginRightAuto});
	if (property == "margin-bottom") return removeInlineStyleProperties(id, {Property::MarginBottom, Property::MarginBottomExpression, Property::MarginBottomAuto});
	if (property == "margin-left") return removeInlineStyleProperties(id, {Property::MarginLeft, Property::MarginLeftExpression, Property::MarginLeftAuto});
	if (property == "position") return removeInlineStyleProperties(id, {Property::Position});
	if (property == "top") return removeInlineStyleProperties(id, {Property::Top, Property::TopPercent});
	if (property == "right") return removeInlineStyleProperties(id, {Property::Right, Property::RightPercent});
	if (property == "bottom") return removeInlineStyleProperties(id, {Property::Bottom, Property::BottomPercent});
	if (property == "left") return removeInlineStyleProperties(id, {Property::Left, Property::LeftPercent});
	if (property == "inset")
		return removeInlineStyleProperties(id,
		                                   {Property::Top,
		                                    Property::Right,
		                                    Property::Bottom,
		                                    Property::Left,
		                                    Property::TopPercent,
		                                    Property::RightPercent,
		                                    Property::BottomPercent,
		                                    Property::LeftPercent});
	if (property == "box-sizing") return removeInlineStyleProperties(id, {Property::BoxSizing});
	if (property == "float") return removeInlineStyleProperties(id, {Property::Float});
	if (property == "margin-trim") return removeInlineStyleProperties(id, {Property::MarginTrim});
#if GEA_CSS_TABLES
	if (property == "border-spacing") return removeInlineStyleProperties(id, {Property::BorderSpacing});
	if (property == "border-collapse") return removeInlineStyleProperties(id, {Property::BorderCollapse});
#endif
	if (property == "line-clamp" || property == "-webkit-line-clamp")
		return removeInlineStyleProperties(id, {Property::MaxLines, Property::LineClampContinue, Property::LineClampDiscard, Property::BlockEllipsis, Property::BlockEllipsisString, Property::LineClampAuto});
	if (property == "max-lines") return removeInlineStyleProperties(id, {Property::MaxLines});
	if (property == "continue") return removeInlineStyleProperties(id, {Property::LineClampContinue, Property::LineClampDiscard});
	if (property == "block-ellipsis") return removeInlineStyleProperties(id, {Property::BlockEllipsis, Property::BlockEllipsisString});
	if (property == "columns") return removeInlineStyleProperties(id, {Property::ColumnCountSet, Property::ColumnWidthSet, Property::ColumnCount, Property::ColumnWidth});
	if (property == "column-count") return removeInlineStyleProperties(id, {Property::ColumnCountSet, Property::ColumnCount});
	if (property == "column-width") return removeInlineStyleProperties(id, {Property::ColumnWidthSet, Property::ColumnWidth});
	if (property == "column-fill") return removeInlineStyleProperties(id, {Property::ColumnFillAuto});
	if (property == "column-span") return removeInlineStyleProperties(id, {Property::ColumnSpanAll});
	if (property == "break-before") return removeInlineStyleProperties(id, {Property::BreakBeforeColumn});
	if (property == "break-after") return removeInlineStyleProperties(id, {Property::BreakAfterColumn});
	if (property == "clear") return removeInlineStyleProperties(id, {Property::Clear});
	if (property == "direction") return removeInlineStyleProperties(id, {Property::Direction});
	if (property == "writing-mode") return removeInlineStyleProperties(id, {Property::WritingMode});
	if (property == "flex-flow") return removeInlineStyleProperties(id, {Property::FlexDirection, Property::FlexWrap});
	if (property == "row-gap") return removeInlineStyleProperties(id, {Property::RowGap, Property::RowGapPercent});
	if (property == "column-gap") return removeInlineStyleProperties(id, {Property::ColumnGap, Property::ColumnGapPercent});
	if (property == "order") return removeInlineStyleProperties(id, {Property::Order});
	if (property == "z-index") return removeInlineStyleProperties(id, {Property::ZIndex});
	if (property == "background")
		return removeInlineStyleProperties(id, {Property::BackgroundColor, Property::BackgroundAlpha, Property::BackgroundImage, Property::BackgroundClip, Property::HasBackground, Property::BackgroundSizeList, Property::BackgroundPositionList, Property::BackgroundRepeatList, Property::BackgroundAttachmentList, Property::BackgroundOriginList});
	if (property == "background-clip") return removeInlineStyleProperties(id, {Property::BackgroundClip});
#if GEA_CSS_BACKGROUND_BLEND
	if (property == "background-blend-mode") return removeInlineStyleProperties(id, {Property::BackgroundBlendMode});
#endif
#if GEA_CSS_BORDER_IMAGE
	if (property == "border-image")
		return removeInlineStyleProperties(id, {Property::BorderImageSource, Property::BorderImageSlice, Property::BorderImageWidth,
		                                        Property::BorderImageOutset, Property::BorderImageRepeat});
	if (property == "border-image-source") return removeInlineStyleProperties(id, {Property::BorderImageSource});
	if (property == "border-image-slice") return removeInlineStyleProperties(id, {Property::BorderImageSlice});
	if (property == "border-image-width") return removeInlineStyleProperties(id, {Property::BorderImageWidth});
	if (property == "border-image-outset") return removeInlineStyleProperties(id, {Property::BorderImageOutset});
	if (property == "border-image-repeat") return removeInlineStyleProperties(id, {Property::BorderImageRepeat});
#endif
	if (property == "background-size") return removeInlineStyleProperties(id, {Property::BackgroundSizeList});
	if (property == "background-position") return removeInlineStyleProperties(id, {Property::BackgroundPositionList});
	if (property == "background-repeat") return removeInlineStyleProperties(id, {Property::BackgroundRepeatList});
	if (property == "background-attachment") return removeInlineStyleProperties(id, {Property::BackgroundAttachmentList});
	if (property == "background-origin") return removeInlineStyleProperties(id, {Property::BackgroundOriginList});

	if (property == "background-color")
		return removeInlineStyleProperties(id, {Property::BackgroundColor, Property::BackgroundAlpha});
	if (property == "background-image")
		return removeInlineStyleProperties(id, {Property::BackgroundImage});
	if (property == "color") return removeInlineStyleProperties(id, {Property::Color, Property::ColorAlpha});
	if (property == "opacity") return removeInlineStyleProperties(id, {Property::Opacity});
	if (property == "border-color") return removeInlineStyleProperties(id, {Property::BorderColor, Property::BorderColorCurrent, Property::BorderAlpha, Property::BorderTopColor, Property::BorderRightColor, Property::BorderBottomColor, Property::BorderLeftColor, Property::BorderTopAlpha, Property::BorderTopColorCurrent, Property::BorderRightAlpha, Property::BorderRightColorCurrent, Property::BorderBottomAlpha, Property::BorderBottomColorCurrent, Property::BorderLeftAlpha, Property::BorderLeftColorCurrent});
	if (property == "border-width") return removeInlineStyleProperties(id, {Property::BorderWidth, Property::BorderTopWidth, Property::BorderRightWidth, Property::BorderBottomWidth, Property::BorderLeftWidth});
	if (property == "border") return removeInlineStyleProperties(id, {Property::BorderRelief, Property::BorderTopRelief, Property::BorderRightRelief, Property::BorderBottomRelief, Property::BorderLeftRelief, Property::BorderWidth, Property::BorderTopWidth, Property::BorderRightWidth, Property::BorderBottomWidth, Property::BorderLeftWidth, Property::BorderColor, Property::BorderColorCurrent, Property::BorderAlpha, Property::BorderTopColor, Property::BorderRightColor, Property::BorderBottomColor, Property::BorderLeftColor, Property::BorderTopAlpha, Property::BorderTopColorCurrent, Property::BorderRightAlpha, Property::BorderRightColorCurrent, Property::BorderBottomAlpha, Property::BorderBottomColorCurrent, Property::BorderLeftAlpha, Property::BorderLeftColorCurrent});
	if (property == "border-top") return removeInlineStyleProperties(id, {Property::BorderTopRelief, Property::BorderTopWidth, Property::BorderTopColor, Property::BorderTopAlpha, Property::BorderTopColorCurrent});
	if (property == "border-right") return removeInlineStyleProperties(id, {Property::BorderRightRelief, Property::BorderRightWidth, Property::BorderRightColor, Property::BorderRightAlpha, Property::BorderRightColorCurrent});
	if (property == "border-bottom") return removeInlineStyleProperties(id, {Property::BorderBottomRelief, Property::BorderBottomWidth, Property::BorderBottomColor, Property::BorderBottomAlpha, Property::BorderBottomColorCurrent});
	if (property == "border-left") return removeInlineStyleProperties(id, {Property::BorderLeftRelief, Property::BorderLeftWidth, Property::BorderLeftColor, Property::BorderLeftAlpha, Property::BorderLeftColorCurrent});
	if (property == "border-top-width") return removeInlineStyleProperties(id, {Property::BorderTopWidth});
	if (property == "border-right-width") return removeInlineStyleProperties(id, {Property::BorderRightWidth});
	if (property == "border-bottom-width") return removeInlineStyleProperties(id, {Property::BorderBottomWidth});
	if (property == "border-left-width") return removeInlineStyleProperties(id, {Property::BorderLeftWidth});
	if (property == "border-top-color") return removeInlineStyleProperties(id, {Property::BorderTopColor, Property::BorderTopAlpha, Property::BorderTopColorCurrent});
	if (property == "border-right-color") return removeInlineStyleProperties(id, {Property::BorderRightColor, Property::BorderRightAlpha, Property::BorderRightColorCurrent});
	if (property == "border-bottom-color") return removeInlineStyleProperties(id, {Property::BorderBottomColor, Property::BorderBottomAlpha, Property::BorderBottomColorCurrent});
	if (property == "border-left-color") return removeInlineStyleProperties(id, {Property::BorderLeftColor, Property::BorderLeftAlpha, Property::BorderLeftColorCurrent});
	if (property == "border-radius")
		return removeInlineStyleProperties(id,
		                                   {Property::BorderRadiusTopLeft,
		                                    Property::BorderRadiusTopRight,
		                                    Property::BorderRadiusBottomRight,
		                                    Property::BorderRadiusBottomLeft,
		                                    Property::BorderRadiusTopLeftPercent,
		                                    Property::BorderRadiusTopRightPercent,
		                                    Property::BorderRadiusBottomRightPercent,
		                                    Property::BorderRadiusBottomLeftPercent});
	if (property == "border-top-left-radius")
		return removeInlineStyleProperties(id, {Property::BorderRadiusTopLeft, Property::BorderRadiusTopLeftPercent});
	if (property == "border-top-right-radius")
		return removeInlineStyleProperties(id, {Property::BorderRadiusTopRight, Property::BorderRadiusTopRightPercent});
	if (property == "border-bottom-right-radius")
		return removeInlineStyleProperties(id, {Property::BorderRadiusBottomRight, Property::BorderRadiusBottomRightPercent});
	if (property == "border-bottom-left-radius")
		return removeInlineStyleProperties(id, {Property::BorderRadiusBottomLeft, Property::BorderRadiusBottomLeftPercent});
	if (property == "font-family") return removeInlineStyleProperties(id, {Property::FontId});
	if (property == "font-size") return removeInlineStyleProperties(id, {Property::FontSize});
	if (property == "font-weight") return removeInlineStyleProperties(id, {Property::FontWeight});
	if (property == "line-height") return removeInlineStyleProperties(id, {Property::LineHeight, Property::LineHeightExpression, Property::LineHeightMultiplier});
	if (property == "text-align") return removeInlineStyleProperties(id, {Property::TextAlign});
	if (property == "text-align-last") return removeInlineStyleProperties(id, {Property::TextAlignLast});
	if (property == "text-wrap" || property == "text-wrap-style") return removeInlineStyleProperties(id, {Property::TextWrapStyle});
#if GEA_CSS_TEXT_EMPHASIS
	if (property == "text-emphasis") return removeInlineStyleProperties(id, {Property::TextEmphasisStyle, Property::TextEmphasisColorMode, Property::TextEmphasisColor});
	if (property == "text-emphasis-style") return removeInlineStyleProperties(id, {Property::TextEmphasisStyle});
	if (property == "text-emphasis-color") return removeInlineStyleProperties(id, {Property::TextEmphasisColorMode, Property::TextEmphasisColor});
	if (property == "text-emphasis-position") return removeInlineStyleProperties(id, {Property::TextEmphasisPosition});
#endif
#if GEA_CSS_TEXT_FILL_COLOR
	if (property == "-webkit-text-fill-color") return removeInlineStyleProperties(id, {Property::TextFillMode, Property::TextFillColor, Property::TextFillAlpha});
#endif
	if (property == "vertical-align") return removeInlineStyleProperties(id, {Property::VerticalAlign});
	if (property == "text-decoration" || property == "text-decoration-line")
		return removeInlineStyleProperties(id, {Property::TextDecoration});
	if (property == "text-transform") return removeInlineStyleProperties(id, {Property::TextTransform});
	if (property == "letter-spacing") return removeInlineStyleProperties(id, {Property::LetterSpacing});
	if (property == "border-style") return removeInlineStyleProperties(id, {Property::BorderRelief, Property::BorderTopRelief, Property::BorderRightRelief, Property::BorderBottomRelief, Property::BorderLeftRelief});
	if (property == "border-top-style") return removeInlineStyleProperties(id, {Property::BorderTopRelief});
	if (property == "border-right-style") return removeInlineStyleProperties(id, {Property::BorderRightRelief});
	if (property == "border-bottom-style") return removeInlineStyleProperties(id, {Property::BorderBottomRelief});
	if (property == "border-left-style") return removeInlineStyleProperties(id, {Property::BorderLeftRelief});
	if (property == "white-space") return removeInlineStyleProperties(id, {Property::WhiteSpace});
	if (property == "text-overflow") return removeInlineStyleProperties(id, {Property::TextOverflow});
	if (property == "transform-style") return removeInlineStyleProperties(id, {Property::TransformStyle});
	if (property == "visibility") return removeInlineStyleProperties(id, {Property::Visibility});
	if (property == "backface-visibility") return removeInlineStyleProperties(id, {Property::Backface});
	if (property == "pointer-events") return removeInlineStyleProperties(id, {Property::PointerEvents});
	if (property == "overflow") return removeInlineStyleProperties(id, {Property::Overflow, Property::OverflowX, Property::OverflowY});
	if (property == "overflow-x") return removeInlineStyleProperties(id, {Property::OverflowX});
	if (property == "overflow-y") return removeInlineStyleProperties(id, {Property::OverflowY});
	if (property == "mask-image" || property == "-webkit-mask-image")
		return removeInlineStyleProperties(id, {Property::MaskRightFadeWidth});
	if (property == "transform")
		return removeInlineStyleProperties(id,
		                                   {Property::TransformPresent, Property::TransformTranslateOuterAxes, Property::TransformRotate,
		                                    Property::TransformRotateX,
		                                    Property::TransformRotateY,
		                                    Property::TransformTranslateX,
		                                    Property::TransformTranslateY,
		                                    Property::TransformTranslateZ,
		                                    Property::TransformTranslateXPercent,
		                                    Property::TransformTranslateYPercent,
	                                    Property::TransformScaleX,
	                                    Property::TransformScaleY,
	                                    Property::TransformScaleZ});
	if (property == "rotate") return removeInlineStyleProperties(id, {Property::RotatePresent, Property::RotateAngle, Property::RotateAxisX, Property::RotateAxisY, Property::RotateAxisZ});
	if (property == "translate") return removeInlineStyleProperties(id, {Property::TranslatePresent, Property::TranslateX, Property::TranslateY, Property::TranslateZ, Property::TranslateXPercent, Property::TranslateYPercent});
	if (property == "scale") return removeInlineStyleProperties(id, {Property::ScalePresent, Property::ScaleX, Property::ScaleY, Property::ScaleZ});
	if (property == "filter") return removeInlineStyleProperties(id, {Property::FilterPresent, Property::FilterBlur});
	if (property == "box-shadow")
		return removeInlineStyleProperties(id,
		                                   {Property::BoxShadowInset,
		                                    Property::BoxShadowOffsetX,
		                                    Property::BoxShadowOffsetY,
		                                    Property::BoxShadowBlur,
		                                    Property::BoxShadowSpread,
		                                    Property::BoxShadowColor,
		                                    Property::BoxShadowAlpha});
	if (property == "transform-origin")
		return removeInlineStyleProperties(id, {Property::TransformOriginX, Property::TransformOriginY});
	if (property == "perspective") return removeInlineStyleProperties(id, {Property::Perspective});
	if (property == "perspective-origin")
		return removeInlineStyleProperties(id, {Property::PerspectiveOriginX, Property::PerspectiveOriginY});
	return false;
}

void replayInlineStyles(int node)
{
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return;
	if (const NodeRareData *rd = rareDataFor(node))
		for (std::size_t i = 0, n = rd->inlineStyles.size(); i < n; ++i) {
			const NodeStyleOverride &entry = rd->inlineStyles.at(i);
			Tree::instance().setStyleFromClass(node, entry.property, entry.value);
		}
#if GEA_CSS_GRID
	if (const NodeRareData *rd = rareDataFor(node)) {
		// Copy the atoms before replay: resolving authored values can touch
		// pooled style storage. Resolve variables and font-relative tracks anew.
		const CssAtomId templates[2] = {rd->inlineGridTemplates[0], rd->inlineGridTemplates[1]};
		const int shorthandMask = rd->inlineGridShorthandMask;
		for (int axis = 0; axis < 2; ++axis) {
			if (templates[axis] == kInvalidCssAtom) continue;
			std::string value = cssAtomText(templates[axis]);
			if (shorthandMask & (1 << axis)) {
				std::string rows, columns;
				if (!splitGridTemplate(resolveCssVarsForNode(value, node), rows, columns)) continue;
				value = axis == 0 ? columns : rows;
			}
			applyPropertyWithSource(NodeHandle(node), axis == 0 ? CssDeclarationId::GridTemplateColumns : CssDeclarationId::GridTemplateRows,
			                        value, StyleApplicationSource::ClassRule);
		}
	}
#endif
}

#if GEA_UI_IMAGE_NODES
struct ImageDimensionHint {
	double value = -1;
	bool percentage = false;
};

ImageDimensionHint parseImageDimensionHint(const char *value)
{
	if (!value) return {};
	while (*value == ' ' || *value == '\t' || *value == '\r' ||
	       *value == '\n' || *value == '\f') ++value;
	if (*value < '0' || *value > '9') return {};

	double number = 0;
	while (*value >= '0' && *value <= '9') {
		number = number * 10 + (*value++ - '0');
	}
	if (*value == '.') {
		++value;
		for (double place = 0.1; *value >= '0' && *value <= '9'; place *= 0.1) {
			number += (*value++ - '0') * place;
		}
	}
	return {number, *value == '%'};
}

void applyImageDimensionHints(int node)
{
	auto &tree = Tree::instance();
	const auto width = parseImageDimensionHint(tree.getAttribute(node, "width"));
	const auto height = parseImageDimensionHint(tree.getAttribute(node, "height"));

	const auto apply = [&](ImageDimensionHint hint, Property length, Property percentage) {
		if (hint.value < 0) return;
		if (hint.percentage) {
			tree.setStyleFromClass(node, percentage, roundToInt(std::min(32767.0, hint.value * 10)));
		} else {
			tree.setStyleFromClass(node, length, roundToInt(std::min(32767.0, hint.value * g_device_pixel_ratio)));
		}
	};
	apply(width, Property::Width, Property::WidthPercent);
	apply(height, Property::Height, Property::HeightPercent);
#if GEA_CSS_ASPECT_RATIO
	if (!width.percentage && !height.percentage && width.value > 0 && height.value > 0) {
		// A negative ratio encodes CSS 'auto <ratio>': use the natural ratio
		// once the image is available, otherwise use the attribute pair.
		const float ratio = static_cast<float>(-width.value / height.value);
		int encoded;
		std::memcpy(&encoded, &ratio, sizeof(encoded));
		tree.setStyleFromClass(node, Property::AspectRatio, encoded);
	}
#endif
}
#endif

void applyDefaultStyleOverrides(int node)
{
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return;
	if (const NodeRareData *rd = rareDataFor(node))
		for (std::size_t i = 0, n = rd->defaultStyles.size(); i < n; ++i) {
			const NodeStyleOverride &entry = rd->defaultStyles.at(i);
			Tree::instance().setStyleFromClass(node, entry.property, entry.value);
		}
#if GEA_UI_IMAGE_NODES
	if (state.nodes[node].type == NodeType::Image) applyImageDimensionHints(node);
#endif
}

#if GEA_CSS_PSEUDO_ELEMENTS
int16_t g_pseudoBeforeTagId = -1;
int16_t g_pseudoAfterTagId = -1;

int16_t pseudoBeforeTagId()
{
	if (g_pseudoBeforeTagId < 0) g_pseudoBeforeTagId = internTag("::before");
	return g_pseudoBeforeTagId;
}

int16_t pseudoAfterTagId()
{
	if (g_pseudoAfterTagId < 0) g_pseudoAfterTagId = internTag("::after");
	return g_pseudoAfterTagId;
}

int16_t pseudoTagId(CssRule::PseudoElement pseudo)
{
	return pseudo == CssRule::PseudoElement::Before ? pseudoBeforeTagId() : pseudoAfterTagId();
}

bool isGeneratedPseudoNode(const Node &node)
{
	const int16_t tag = node.tag_id;
	return tag == pseudoBeforeTagId() || tag == pseudoAfterTagId();
}

#else
constexpr bool isGeneratedPseudoNode(const Node &) { return false; }
#endif

std::string normalizeSelectorText(const std::string &selector)
{
	std::string out = trimCssValue(selector);
	std::size_t write = 0;
	bool previousSpace = false;
	for (std::size_t read = 0; read < out.size(); ++read) {
		const unsigned char c = static_cast<unsigned char>(out[read]);
		if (c <= ' ') {
			if (!previousSpace) out[write++] = ' ';
			previousSpace = true;
		} else {
			out[write++] = out[read];
			previousSpace = false;
		}
	}
	out.resize(write);
	if (!out.empty() && out.back() == ' ') out.pop_back();
	return out;
}

bool isRootNode(int node)
{
	const auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return false;
	const int mountedRoot = Tree::instance().mountedRoot();
	if (mountedRoot >= 0) return node == mountedRoot;
	return state.nodes[node].parent < 0;
}

// The element sibling before node; text and generated content are not elements.
int previousElementSibling(int node)
{
	const auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return -1;
	for (int sibling = state.nodes[node].prev_sibling; sibling >= 0; sibling = state.nodes[sibling].prev_sibling)
		if (!isGeneratedPseudoNode(state.nodes[sibling]) && !isAnonymousTextNode(state.nodes[sibling])) return sibling;
	return -1;
}

bool isFirstElementChild(int node)
{
	const auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return false;
	const int parent = state.nodes[node].parent;
	if (parent < 0 || parent >= state.nodeCount) return false;
	for (int child = state.nodes[parent].first_child; child >= 0; child = state.nodes[child].next_sibling) {
		if (isGeneratedPseudoNode(state.nodes[child]) || isAnonymousTextNode(state.nodes[child])) continue;
		return child == node;
	}
	return false;
}

bool isLastElementChild(int node)
{
	const auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return false;
	const int parent = state.nodes[node].parent;
	if (parent < 0 || parent >= state.nodeCount) return false;
	for (int child = state.nodes[parent].last_child; child >= 0; child = state.nodes[child].prev_sibling) {
		if (isGeneratedPseudoNode(state.nodes[child]) || isAnonymousTextNode(state.nodes[child])) continue;
		return child == node;
	}
	return false;
}

template <typename T, std::size_t InlineCount>
struct SmallSelectorList {
	T inlineValues[InlineCount]{};
	std::vector<T> spillValues;
	std::uint8_t inlineCount = 0;
	bool spilled = false;

	std::size_t size() const { return spilled ? spillValues.size() : inlineCount; }
	bool empty() const { return size() == 0; }

	T &at(std::size_t index)
	{
		return spilled ? spillValues[index] : inlineValues[index];
	}

	const T &at(std::size_t index) const
	{
		return spilled ? spillValues[index] : inlineValues[index];
	}

	T &front() { return at(0); }
	const T &front() const { return at(0); }
	T &back() { return at(size() - 1); }
	const T &back() const { return at(size() - 1); }

	void push_back(const T &value)
	{
		if (!spilled && inlineCount < InlineCount) {
			inlineValues[inlineCount++] = value;
			return;
		}
		ensureSpilled();
		spillValues.push_back(value);
	}

	void push_back(T &&value)
	{
		if (!spilled && inlineCount < InlineCount) {
			inlineValues[inlineCount++] = std::move(value);
			return;
		}
		ensureSpilled();
		spillValues.push_back(std::move(value));
	}

private:
	void ensureSpilled()
	{
		if (spilled) return;
		spillValues.assign(inlineValues, inlineValues + inlineCount);
		spilled = true;
	}
};

bool equalsLiteral(const char *text, std::size_t length, const char *literal)
{
	const std::size_t literalLength = std::strlen(literal ? literal : "");
	return length == literalLength && std::memcmp(text ? text : "", literal ? literal : "", length) == 0;
}

// A simple (compound) selector parsed into its constituents. `valid` is false for
// syntactically unmatchable inputs (empty, contains "::", unknown pseudo, bad
// marker). The match against a specific node stays per-call; only the parse is
// cached, since parsing the compound string each call dominated selector matching
// during recompute.
struct ParsedSimpleSelector {
	int16_t tagId = -1;
	CssAtomId idAtom = kInvalidCssAtom;
	[[no_unique_address]] SmallSelectorList<CssAtomId, 4> classIds;
	bool hasTag = false;
	bool wantsRoot = false;
	bool wantsFirstChild = false;
	bool wantsLastChild = false;
	bool wantsHover = false;
	bool rootTag = false;
	bool hasMatcher = false;
	bool valid = true;
};

ParsedSimpleSelector parseSimpleSelector(const char *rawSimple, std::size_t rawLength)
{
	ParsedSimpleSelector p;
	const char *simple = rawSimple ? rawSimple : "";
	std::size_t startOffset = 0;
	std::size_t endOffset = rawLength;
	while (startOffset < endOffset && static_cast<unsigned char>(simple[startOffset]) <= ' ') ++startOffset;
	while (endOffset > startOffset && static_cast<unsigned char>(simple[endOffset - 1]) <= ' ') --endOffset;
	if (startOffset == endOffset) {
		p.valid = false;
		return p;
	}
	for (std::size_t j = startOffset; j + 1 < endOffset; ++j) {
		if (simple[j] == ':' && simple[j + 1] == ':') {
			p.valid = false;
			return p;
		}
	}
	std::size_t i = startOffset;
	if (simple[i] != '.' && simple[i] != '#' && simple[i] != ':') {
		const std::size_t start = i;
		while (i < endOffset && simple[i] != '.' && simple[i] != '#' && simple[i] != ':') ++i;
		const std::string tag = toLowerAscii(std::string(simple + start, i - start));
		p.hasTag = tag != "*";
		p.hasMatcher = tag == "*";
		if (tag == "body" || tag == "html")
			p.rootTag = true;
		else
			p.tagId = internTag(tag.c_str());
	}
	while (i < endOffset) {
		const char marker = simple[i++];
		const std::size_t start = i;
		if (marker == '.') {
			while (i < endOffset && simple[i] != '.' && simple[i] != '#' && simple[i] != ':') ++i;
			p.classIds.push_back(internCssAtom(simple + start, i - start));
		} else if (marker == '#') {
			while (i < endOffset && simple[i] != '.' && simple[i] != '#' && simple[i] != ':') ++i;
			p.idAtom = internCssAtom(simple + start, i - start);
		} else if (marker == ':') {
			while (i < endOffset && simple[i] != '.' && simple[i] != '#' && simple[i] != ':') ++i;
			const std::size_t pseudoLength = i - start;
			if (equalsLiteral(simple + start, pseudoLength, "root")) p.wantsRoot = true;
			else if (equalsLiteral(simple + start, pseudoLength, "first-child")) p.wantsFirstChild = true;
			else if (equalsLiteral(simple + start, pseudoLength, "last-child")) p.wantsLastChild = true;
			else if (equalsLiteral(simple + start, pseudoLength, "hover")) p.wantsHover = true;
			else { p.valid = false; return p; }
		} else {
			p.valid = false;
			return p;
		}
	}
	p.hasMatcher = p.hasMatcher || p.wantsRoot || p.wantsFirstChild || p.wantsLastChild || p.wantsHover ||
	               p.hasTag || p.idAtom != kInvalidCssAtom || !p.classIds.empty();
	return p;
}

struct SelectorPart {
	[[no_unique_address]] ParsedSimpleSelector simple;
	bool directParent = false;
	// Relation to the part on its left: 1 next sibling (+), 2 any earlier sibling (~).
	std::uint8_t sibling = 0;
};

struct SelectorPlan {
	// The lists have nontrivial ownership and trailing padding. Let adjacent
	// scalar fields occupy that padding without changing any access path.
	[[no_unique_address]] SmallSelectorList<SelectorPart, 4> parts;
	bool rightmostRoot = false;
	bool valid = true;
	[[no_unique_address]] SmallSelectorList<CssAtomId, 4> ancestorClasses;
	[[no_unique_address]] SmallSelectorList<CssAtomId, 4> siblingClasses;
	[[no_unique_address]] SmallSelectorList<int16_t, 4> siblingTags;
	CssAtomId rightmostId = kInvalidCssAtom;
	[[no_unique_address]] SmallSelectorList<int16_t, 4> ancestorTags;
	CssAtomId rightmostClass = kInvalidCssAtom;
	int16_t rightmostTag = -1;
	int specificity = 0;
};

template <typename T>
void appendUnique(SmallSelectorList<T, 4> &values, T value)
{
	for (std::size_t i = 0, n = values.size(); i < n; ++i)
		if (values.at(i) == value) return;
	values.push_back(value);
}

int simpleSelectorSpecificity(const ParsedSimpleSelector &simple)
{
	int ids = simple.idAtom == kInvalidCssAtom ? 0 : 1;
	int classes = static_cast<int>(simple.classIds.size());
	if (simple.wantsRoot) classes += 1;
	if (simple.wantsFirstChild) classes += 1;
	if (simple.wantsLastChild) classes += 1;
	if (simple.wantsHover) classes += 1;
	const int elements = simple.hasTag ? 1 : 0;
	return ids * 10000 + classes * 100 + elements;
}

void finishSelectorPlan(SelectorPlan &plan)
{
	if (plan.parts.empty()) {
		plan.valid = false;
		return;
	}

	const ParsedSimpleSelector &rightmost = plan.parts.back().simple;
	if (rightmost.idAtom != kInvalidCssAtom) {
		plan.rightmostId = rightmost.idAtom;
	} else if (!rightmost.classIds.empty() && rightmost.classIds.front() != kInvalidCssAtom) {
		plan.rightmostClass = rightmost.classIds.front();
	} else if (rightmost.hasTag && !rightmost.rootTag && rightmost.tagId >= 0) {
		plan.rightmostTag = rightmost.tagId;
	} else if (rightmost.wantsRoot || rightmost.rootTag) {
		plan.rightmostRoot = true;
	}

	for (std::size_t p = 0; p + 1 < plan.parts.size(); ++p) {
		// A part joined to the next by + or ~ matches an earlier sibling, not an
		// ancestor: a change to it restyles the siblings that follow.
		const bool sibling = plan.parts.at(p + 1).sibling != 0;
		const ParsedSimpleSelector &ancestor = plan.parts.at(p).simple;
		for (std::size_t c = 0, n = ancestor.classIds.size(); c < n; ++c) {
			const CssAtomId cls = ancestor.classIds.at(c);
			if (cls != kInvalidCssAtom) appendUnique(sibling ? plan.siblingClasses : plan.ancestorClasses, cls);
		}
		if (ancestor.hasTag && !ancestor.rootTag && ancestor.tagId >= 0)
			appendUnique(sibling ? plan.siblingTags : plan.ancestorTags, ancestor.tagId);
	}
}

SelectorPlan parseNormalizedSelectorPlan(const char *selectorText, std::size_t selectorLength)
{
	SelectorPlan plan;
	const char *selector = selectorText ? selectorText : "";
	bool nextDirect = false;
	std::uint8_t nextSibling = 0;
	auto combinator = [](char c) { return c == '>' || c == '+' || c == '~'; };
	std::size_t i = 0;
	while (i < selectorLength) {
		while (i < selectorLength && static_cast<unsigned char>(selector[i]) <= ' ') ++i;
		if (i >= selectorLength) break;
		if (combinator(selector[i])) {
			nextDirect = selector[i] == '>';
			nextSibling = selector[i] == '+' ? 1 : selector[i] == '~' ? 2 : 0;
			++i;
			continue;
		}
		const std::size_t start = i;
		while (i < selectorLength && static_cast<unsigned char>(selector[i]) > ' ' && !combinator(selector[i])) ++i;
		if (i <= start) continue;
		SelectorPart part;
		part.simple = parseSimpleSelector(selector + start, i - start);
		part.directParent = nextDirect;
		part.sibling = nextSibling;
		nextDirect = false;
		nextSibling = 0;
		if (!part.simple.valid) plan.valid = false;
		plan.specificity += simpleSelectorSpecificity(part.simple);
		plan.parts.push_back(std::move(part));
	}
	finishSelectorPlan(plan);
	return plan;
}

SelectorPlan parseSelectorPlan(const std::string &rawSelector)
{
	const std::string selector = normalizeSelectorText(rawSelector);
	return parseNormalizedSelectorPlan(selector.c_str(), selector.size());
}

std::vector<SelectorPlan> &selectorPlans()
{
	static std::vector<SelectorPlan> plans;
	return plans;
}

std::unordered_map<std::string, std::uint16_t> &selectorPlanCache()
{
	static std::unordered_map<std::string, std::uint16_t> cache;
	return cache;
}

std::uint16_t compileSelectorPlan(const CssText &selector)
{
	if (selector.empty()) return kNoSelectorPlan;
	const std::string key(selector.c_str(), selector.length);
	auto &cache = selectorPlanCache();
	const auto cached = cache.find(key);
	if (cached != cache.end()) return cached->second;
	auto &plans = selectorPlans();
	if (plans.size() >= 0xFFFFu) return kNoSelectorPlan;
	plans.push_back(parseNormalizedSelectorPlan(key.c_str(), key.size()));
	const auto handle = static_cast<std::uint16_t>(plans.size() - 1);
	cache.emplace(key, handle);
	return handle;
}

ParsedSimpleSelector staticSimpleSelectorForSpec(const StaticStyleSimpleSelectorSpec &spec)
{
	ParsedSimpleSelector p;
	if (spec.tag && spec.tag[0] != '\0') {
		const std::string tag = toLowerAscii(spec.tag);
		p.hasTag = tag != "*";
		p.hasMatcher = tag == "*";
		if (tag == "body" || tag == "html")
			p.rootTag = true;
		else
			p.tagId = internTag(tag.c_str());
	}
	if (spec.id && spec.id[0] != '\0')
		p.idAtom = internCssAtom(spec.id);
	for (const char *className : spec.classes) {
		if (!className || className[0] == '\0') continue;
		p.classIds.push_back(internCssAtom(className));
	}
	p.wantsRoot = spec.wantsRoot;
	p.wantsFirstChild = spec.wantsFirstChild;
	p.wantsLastChild = spec.wantsLastChild;
	p.wantsHover = spec.wantsHover;
	p.hasMatcher = p.hasMatcher || p.wantsRoot || p.wantsFirstChild || p.wantsLastChild || p.wantsHover ||
	               p.hasTag || p.idAtom != kInvalidCssAtom || !p.classIds.empty();
	p.valid = p.hasMatcher;
	return p;
}

std::uint16_t storeStaticSelectorPlan(const char *selector,
                                      std::initializer_list<StaticStyleSelectorPartSpec> parts)
{
	const char *selectorText = selector ? selector : "";
	const SelectorTextSlice selectorSlice = selectorTextWithoutPseudo(selectorText, std::strlen(selectorText));
	if (!selectorSlice.data || selectorSlice.length == 0) return kNoSelectorPlan;
	const std::string key(selectorSlice.data, selectorSlice.length);
	auto &cache = selectorPlanCache();
	const auto cached = cache.find(key);
	if (cached != cache.end()) return cached->second;
	auto &plans = selectorPlans();
	if (plans.size() >= 0xFFFFu) return kNoSelectorPlan;

	SelectorPlan plan;
	for (const StaticStyleSelectorPartSpec &spec : parts) {
		SelectorPart part;
		part.simple = staticSimpleSelectorForSpec(spec.simple);
		part.directParent = spec.directParent;
		part.sibling = spec.sibling;
		if (!part.simple.valid) plan.valid = false;
		plan.specificity += simpleSelectorSpecificity(part.simple);
		plan.parts.push_back(std::move(part));
	}
	finishSelectorPlan(plan);
	plans.push_back(std::move(plan));
	const auto handle = static_cast<std::uint16_t>(plans.size() - 1);
	cache.emplace(key, handle);
	return handle;
}

const SelectorPlan *selectorPlanForHandle(std::uint16_t handle)
{
	const auto &plans = selectorPlans();
	if (handle == kNoSelectorPlan || static_cast<std::size_t>(handle) >= plans.size()) return nullptr;
	return &plans[static_cast<std::size_t>(handle)];
}

CssAtomId nodeIdAttributeAtom(int node);

bool matchSimpleSelector(int node, const ParsedSimpleSelector &parsed)
{
	const auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return false;
	if (isAnonymousTextNode(state.nodes[node])) return false;
	if (!parsed.valid) return false;
	const bool wantsRoot = parsed.wantsRoot;
	const bool wantsFirstChild = parsed.wantsFirstChild;
	const bool wantsLastChild = parsed.wantsLastChild;

	if (wantsRoot && !isRootNode(node)) return false;
	if (wantsFirstChild && !isFirstElementChild(node)) return false;
	if (wantsLastChild && !isLastElementChild(node)) return false;
	if (parsed.wantsHover && !Tree::instance().isHovered(node)) return false;
	if (parsed.hasTag) {
		if (parsed.rootTag) {
			if (!isRootNode(node)) return false;
		} else if (state.nodes[node].tag_id != parsed.tagId) {
			return false;
		}
	}
	if (parsed.idAtom != kInvalidCssAtom && nodeIdAttributeAtom(node) != parsed.idAtom) return false;
	for (std::size_t i = 0, n = parsed.classIds.size(); i < n; ++i) {
		const CssAtomId classId = parsed.classIds.at(i);
		if (classId == kInvalidCssAtom || !state.classLists[node].containsAtom(classId)) return false;
	}
	return parsed.hasMatcher;
}

void clearSelectorPartsCache()
{
	selectorPlans().clear();
	selectorPlanCache().clear();
}

bool selectorPlanMatchesNode(const SelectorPlan &plan, int node)
{
	const auto &parts = plan.parts;
	if (!plan.valid) return false;
	if (parts.empty()) return false;
	const auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return false;

	int current = node;
	const int last = static_cast<int>(parts.size()) - 1;
	if (!matchSimpleSelector(current, parts.at(static_cast<std::size_t>(last)).simple)) return false;

	for (int target = last - 1; target >= 0; --target) {
		const bool direct = parts.at(static_cast<std::size_t>(target + 1)).directParent;
		const std::uint8_t sibling = parts.at(static_cast<std::size_t>(target + 1)).sibling;
		if (sibling) {
			bool found = false;
			for (int earlier = previousElementSibling(current); earlier >= 0; earlier = sibling == 1 ? -1 : previousElementSibling(earlier)) {
				if (matchSimpleSelector(earlier, parts.at(static_cast<std::size_t>(target)).simple)) {
					current = earlier;
					found = true;
					break;
				}
			}
			if (!found) return false;
			continue;
		}
		const int parent = current >= 0 && current < state.nodeCount ? state.nodes[current].parent : -1;
		if (direct) {
			current = parent;
			if (current < 0) return false;
			if (!matchSimpleSelector(current, parts.at(static_cast<std::size_t>(target)).simple)) return false;
			continue;
		}

		bool found = false;
		for (int ancestor = parent; ancestor >= 0 && ancestor < state.nodeCount; ancestor = state.nodes[ancestor].parent) {
			if (matchSimpleSelector(ancestor, parts.at(static_cast<std::size_t>(target)).simple)) {
				current = ancestor;
				found = true;
				break;
			}
		}
		if (!found) return false;
	}
	return true;
}

bool selectorMatchesNode(const std::string &selector, int node)
{
	const SelectorPlan plan = parseSelectorPlan(selector);
	return selectorPlanMatchesNode(plan, node);
}

bool selectorMatchesNode(const CssRule &rule, int node)
{
	const SelectorPlan *plan = selectorPlanForHandle(rule.selectorPlan);
	return plan && selectorPlanMatchesNode(*plan, node);
}

bool ruleMatchesNode(const CssRule &rule, int node)
{
	if (rule.pseudoElement != CssRule::PseudoElement::None) return false;
	const auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return false;
	switch (rule.selectorType) {
	case CssRule::SelectorType::Class:
		return state.classLists[node].containsAtom(rule.selectorAtom);
	case CssRule::SelectorType::Element:
		return state.nodes[node].tag_id == rule.selectorTagId;
	case CssRule::SelectorType::Selector:
		return selectorMatchesNode(rule, node);
	}
	return false;
}

// --- @media condition evaluation -------------------------------------------
// Conditions are evaluated live against the current viewport. Lengths resolve
// to logical CSS px (physical / DPR) to match CSS author intent; orientation
// and aspect-ratio use the raw dimension ratio (DPR-independent); resolution /
// device-pixel-ratio compare against DPR (in dppx). Empty condition always
// applies. recomputeAllClassStyles() re-runs on resize, so breakpoints reflow.

double mediaLogicalWidth()
{
	const double dpr = g_device_pixel_ratio > 0.0 ? g_device_pixel_ratio : 1.0;
	return g_viewport_width / dpr;
}

double mediaLogicalHeight()
{
	const double dpr = g_device_pixel_ratio > 0.0 ? g_device_pixel_ratio : 1.0;
	return g_viewport_height / dpr;
}

// Parse a media-feature value: ratio "W/H" -> W/H; "Ndpi" -> N/96 dppx;
// "Ndppx"/"Nx" -> N; px / unitless / dpr -> N.
bool parseMediaNumber(const std::string &raw, double &out)
{
	const std::string s = trimCssValue(raw);
	if (s.empty()) return false;
	const std::size_t slash = s.find('/');
	if (slash != std::string::npos) {
		const double w = std::strtod(s.c_str(), nullptr);
		const double h = std::strtod(s.c_str() + slash + 1, nullptr);
		if (h == 0.0) return false;
		out = w / h;
		return true;
	}
	char *end = nullptr;
	const double v = std::strtod(s.c_str(), &end);
	if (end == s.c_str()) return false;
	const std::string unit = trimCssValue(std::string(end));
	if (unit == "dpi") { out = v / 96.0; return true; }
	if (unit == "dppx" || unit == "x") { out = v; return true; }
	out = v;
	return true;
}

enum class CssMediaFeatureKind : std::uint8_t {
	AlwaysFalse,
	Orientation,
	Monochrome,
	Width,
	Height,
	AspectRatio,
	Resolution
};

enum class CssMediaCompare : std::uint8_t {
	Equal,
	Min,
	Max,
	Boolean
};

struct CssMediaTerm {
	CssMediaFeatureKind kind = CssMediaFeatureKind::AlwaysFalse;
	CssMediaCompare compare = CssMediaCompare::Equal;
	double value = 0.0;
	std::uint8_t orientation = 0;  // 1 = portrait, 2 = landscape
};

struct CssMediaQueryPlan {
	bool valid = false;
	std::vector<CssMediaTerm> terms;
};

struct CssMediaConditionPlan {
	std::vector<CssMediaQueryPlan> queries;
};

std::vector<CssMediaConditionPlan> &compiledMediaConditionPlans()
{
	static std::vector<CssMediaConditionPlan> plans;
	return plans;
}

std::unordered_map<std::string, std::uint16_t> &mediaConditionPlanCache()
{
	static std::unordered_map<std::string, std::uint16_t> cache;
	return cache;
}

CssMediaFeatureKind mediaFeatureKindForStatic(StaticStyleMediaFeatureKind kind)
{
	switch (kind) {
	case StaticStyleMediaFeatureKind::Orientation: return CssMediaFeatureKind::Orientation;
	case StaticStyleMediaFeatureKind::Monochrome: return CssMediaFeatureKind::Monochrome;
	case StaticStyleMediaFeatureKind::Width: return CssMediaFeatureKind::Width;
	case StaticStyleMediaFeatureKind::Height: return CssMediaFeatureKind::Height;
	case StaticStyleMediaFeatureKind::AspectRatio: return CssMediaFeatureKind::AspectRatio;
	case StaticStyleMediaFeatureKind::Resolution: return CssMediaFeatureKind::Resolution;
	case StaticStyleMediaFeatureKind::AlwaysFalse: return CssMediaFeatureKind::AlwaysFalse;
	}
	return CssMediaFeatureKind::AlwaysFalse;
}

CssMediaCompare mediaCompareForStatic(StaticStyleMediaCompare compare)
{
	switch (compare) {
	case StaticStyleMediaCompare::Equal: return CssMediaCompare::Equal;
	case StaticStyleMediaCompare::Min: return CssMediaCompare::Min;
	case StaticStyleMediaCompare::Max: return CssMediaCompare::Max;
	case StaticStyleMediaCompare::Boolean: return CssMediaCompare::Boolean;
	}
	return CssMediaCompare::Equal;
}

std::uint16_t storeStaticMediaConditionPlan(const char *condition,
                                            std::initializer_list<StaticStyleMediaQuerySpec> queries)
{
	const char *conditionText = condition ? condition : "";
	if (conditionText[0] == '\0') return kNoMediaConditionPlan;
	const std::string key(conditionText);
	auto &cache = mediaConditionPlanCache();
	const auto cached = cache.find(key);
	if (cached != cache.end()) return cached->second;
	auto &plans = compiledMediaConditionPlans();
	if (plans.size() >= kNoMediaConditionPlan) return kNoMediaConditionPlan;

	CssMediaConditionPlan plan;
	for (const StaticStyleMediaQuerySpec &querySpec : queries) {
		CssMediaQueryPlan query;
		query.valid = querySpec.valid;
		for (const StaticStyleMediaTermSpec &termSpec : querySpec.terms) {
			CssMediaTerm term;
			term.kind = mediaFeatureKindForStatic(termSpec.kind);
			term.compare = mediaCompareForStatic(termSpec.compare);
			term.value = termSpec.value;
			term.orientation = termSpec.orientation;
			query.terms.push_back(term);
		}
		plan.queries.push_back(std::move(query));
	}
	plans.push_back(std::move(plan));
	const auto handle = static_cast<std::uint16_t>(plans.size() - 1);
	cache.emplace(key, handle);
	return handle;
}

void clearMediaConditionPlans()
{
	compiledMediaConditionPlans().clear();
	mediaConditionPlanCache().clear();
}

CssMediaTerm alwaysFalseMediaTerm()
{
	return {};
}

bool mediaFeatureKindForName(const std::string &name, CssMediaFeatureKind &kind, CssMediaCompare &compare)
{
	compare = CssMediaCompare::Equal;
	if (name == "orientation") {
		kind = CssMediaFeatureKind::Orientation;
		return true;
	}
	if (name == "monochrome") {
		kind = CssMediaFeatureKind::Monochrome;
		return true;
	}
	if (name == "min-monochrome") {
		kind = CssMediaFeatureKind::Monochrome;
		compare = CssMediaCompare::Min;
		return true;
	}
	if (name == "max-monochrome") {
		kind = CssMediaFeatureKind::Monochrome;
		compare = CssMediaCompare::Max;
		return true;
	}
	if (name == "width") {
		kind = CssMediaFeatureKind::Width;
		return true;
	}
	if (name == "min-width") {
		kind = CssMediaFeatureKind::Width;
		compare = CssMediaCompare::Min;
		return true;
	}
	if (name == "max-width") {
		kind = CssMediaFeatureKind::Width;
		compare = CssMediaCompare::Max;
		return true;
	}
	if (name == "height") {
		kind = CssMediaFeatureKind::Height;
		return true;
	}
	if (name == "min-height") {
		kind = CssMediaFeatureKind::Height;
		compare = CssMediaCompare::Min;
		return true;
	}
	if (name == "max-height") {
		kind = CssMediaFeatureKind::Height;
		compare = CssMediaCompare::Max;
		return true;
	}
	if (name == "aspect-ratio") {
		kind = CssMediaFeatureKind::AspectRatio;
		return true;
	}
	if (name == "min-aspect-ratio") {
		kind = CssMediaFeatureKind::AspectRatio;
		compare = CssMediaCompare::Min;
		return true;
	}
	if (name == "max-aspect-ratio") {
		kind = CssMediaFeatureKind::AspectRatio;
		compare = CssMediaCompare::Max;
		return true;
	}
	if (name == "resolution" || name == "device-pixel-ratio") {
		kind = CssMediaFeatureKind::Resolution;
		return true;
	}
	if (name == "min-resolution" || name == "min-device-pixel-ratio") {
		kind = CssMediaFeatureKind::Resolution;
		compare = CssMediaCompare::Min;
		return true;
	}
	if (name == "max-resolution" || name == "max-device-pixel-ratio") {
		kind = CssMediaFeatureKind::Resolution;
		compare = CssMediaCompare::Max;
		return true;
	}
	return false;
}

CssMediaTerm compileMediaFeatureTerm(const std::string &name, const std::string &value)
{
	CssMediaFeatureKind kind = CssMediaFeatureKind::AlwaysFalse;
	CssMediaCompare compare = CssMediaCompare::Equal;
	if (!mediaFeatureKindForName(name, kind, compare)) return alwaysFalseMediaTerm();

	CssMediaTerm term;
	term.kind = kind;
	term.compare = compare;
	if (kind == CssMediaFeatureKind::Orientation) {
		const std::string orientation = trimCssValue(value);
		if (orientation == "portrait") term.orientation = 1;
		else if (orientation == "landscape") term.orientation = 2;
		else return alwaysFalseMediaTerm();
		return term;
	}
	double parsed = 0.0;
	if (!parseMediaNumber(value, parsed)) return alwaysFalseMediaTerm();
	term.value = parsed;
	return term;
}

CssMediaQueryPlan compileMediaQueryPlan(const std::string &query)
{
	CssMediaQueryPlan plan;
	const std::string q = trimCssValue(query);
	if (q.empty()) return plan;
	plan.valid = true;
	std::size_t i = 0;
	while (true) {
		const std::size_t open = q.find('(', i);
		if (open == std::string::npos) break;
		const std::size_t close = q.find(')', open);
		if (close == std::string::npos) {
			plan.valid = false;
			plan.terms.clear();
			return plan;
		}
		const std::string feature = q.substr(open + 1, close - open - 1);
		const std::size_t colon = feature.find(':');
		if (colon != std::string::npos) {
			const std::string name = trimCssValue(feature.substr(0, colon));
			const std::string val = trimCssValue(feature.substr(colon + 1));
			plan.terms.push_back(compileMediaFeatureTerm(name, val));
		} else if (trimCssValue(feature) == "monochrome") {
			CssMediaTerm term;
			term.kind = CssMediaFeatureKind::Monochrome;
			term.compare = CssMediaCompare::Boolean;
			plan.terms.push_back(term);
		}
		i = close + 1;
	}
	return plan;
}

std::uint16_t compileMediaConditionPlan(const CssText &condition)
{
	if (condition.empty()) return kNoMediaConditionPlan;
	const std::string raw = condition.str();
	auto &cache = mediaConditionPlanCache();
	const auto cached = cache.find(raw);
	if (cached != cache.end()) return cached->second;
	auto &plans = compiledMediaConditionPlans();
	if (plans.size() >= kNoMediaConditionPlan) return kNoMediaConditionPlan;
	CssMediaConditionPlan plan;
	std::size_t start = 0;
	while (true) {
		const std::size_t comma = raw.find(',', start);
		plan.queries.push_back(compileMediaQueryPlan(raw.substr(start, comma == std::string::npos ? std::string::npos : comma - start)));
		if (comma == std::string::npos) break;
		start = comma + 1;
	}
	plans.push_back(std::move(plan));
	const auto handle = static_cast<std::uint16_t>(plans.size() - 1);
	cache.emplace(raw, handle);
	return handle;
}

// Monochrome bits-per-pixel of the board's panel: 0 on color displays, 1 on
// 1-bit panels (e-paper). Boards set GEA_EMBEDDED_DISPLAY_MONOCHROME=1 in
// their target CMakeLists; this TU compiles per-target so no runtime plumbing
// is needed. Lets stylesheets theme e-ink boards via `@media (monochrome)`.
#ifndef GEA_EMBEDDED_DISPLAY_MONOCHROME
#define GEA_EMBEDDED_DISPLAY_MONOCHROME 0
#endif

bool mediaFeatureMatches(const std::string &name, const std::string &value)
{
	const double w = mediaLogicalWidth();
	const double h = mediaLogicalHeight();
	const double dpr = g_device_pixel_ratio > 0.0 ? g_device_pixel_ratio : 1.0;
	if (name == "orientation") {
		const std::string v = trimCssValue(value);
		if (v == "portrait") return h >= w;
		if (v == "landscape") return w > h;
		return false;
	}
	double n = 0.0;
	if (!parseMediaNumber(value, n)) return false;
	constexpr double mono = GEA_EMBEDDED_DISPLAY_MONOCHROME;
	if (name == "monochrome") return mono == n;
	if (name == "min-monochrome") return mono >= n;
	if (name == "max-monochrome") return mono <= n;
	if (name == "min-width") return w >= n;
	if (name == "max-width") return w <= n;
	if (name == "width") return w == n;
	if (name == "min-height") return h >= n;
	if (name == "max-height") return h <= n;
	if (name == "height") return h == n;
	const double aspect = h != 0.0 ? w / h : 0.0;
	if (name == "min-aspect-ratio") return aspect >= n;
	if (name == "max-aspect-ratio") return aspect <= n;
	if (name == "aspect-ratio") return aspect == n;
	if (name == "min-resolution" || name == "min-device-pixel-ratio") return dpr >= n;
	if (name == "max-resolution" || name == "max-device-pixel-ratio") return dpr <= n;
	if (name == "resolution" || name == "device-pixel-ratio") return dpr == n;
	return false;  // unknown feature -> this query cannot match (CSS semantics)
}

// One query: parenthesized `(feature: value)` terms (AND), with media-type /
// `and` keywords ignored. All present features must match.
bool mediaQueryMatches(const std::string &query)
{
	const std::string q = trimCssValue(query);
	if (q.empty()) return false;
	std::size_t i = 0;
	while (true) {
		const std::size_t open = q.find('(', i);
		if (open == std::string::npos) break;
		const std::size_t close = q.find(')', open);
		if (close == std::string::npos) return false;
		const std::string feature = q.substr(open + 1, close - open - 1);
		const std::size_t colon = feature.find(':');
		if (colon != std::string::npos) {
			const std::string name = trimCssValue(feature.substr(0, colon));
			const std::string val = trimCssValue(feature.substr(colon + 1));
			if (!mediaFeatureMatches(name, val)) return false;
		} else if (trimCssValue(feature) == "monochrome") {
			// Boolean form `(monochrome)`: matches when the panel has any
			// monochrome bits. Other value-less terms stay ignored (the
			// pre-existing behavior) so legacy queries keep matching.
			if (GEA_EMBEDDED_DISPLAY_MONOCHROME <= 0) return false;
		}
		i = close + 1;
	}
	return true;
}

bool viewportMediaQueryMatches(const std::string &query)
{
	std::string rest = trimCssValue(query);
	for (char &ch : rest)
		if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + ('a' - 'A'));
	if (rest.empty()) return false;

	const auto takeWord = [&]() {
		const auto end = rest.find_first_of(" \t\r\n\f(");
		std::string word = rest.substr(0, end);
		rest = end == std::string::npos ? std::string{} : trimCssValue(rest.substr(end));
		return word;
	};
	if (rest.front() == '(') return mediaQueryMatches(rest);
	std::string type = takeWord();
	const bool negate = type == "not";
	if (negate || type == "only") {
		if (negate && !rest.empty() && rest.front() == '(') return !mediaQueryMatches(rest);
		type = takeWord();
	}
	if (type.empty()) return false;
	const bool matchesType = type == "screen" || type == "all";
	if (rest.empty()) return negate != matchesType;
	if (takeWord() != "and" || rest.empty() || rest.front() != '(') return false;
	return negate != (matchesType && mediaQueryMatches(rest));
}

// Full condition: comma-separated queries are OR'd.
bool mediaConditionMatches(const std::string &condition, bool matchViewportType = false)
{
	if (condition.empty()) return true;
	std::size_t start = 0;
	while (true) {
		const std::size_t comma = condition.find(',', start);
		const std::string query = condition.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
		if (matchViewportType ? viewportMediaQueryMatches(query) : mediaQueryMatches(query)) return true;
		if (comma == std::string::npos) break;
		start = comma + 1;
	}
	return false;
}

bool mediaConditionMatches(const CssText &condition)
{
	if (condition.empty()) return true;
	return mediaConditionMatches(condition.str());
}

bool compareMediaNumber(double actual, CssMediaCompare compare, double expected)
{
	switch (compare) {
	case CssMediaCompare::Equal: return actual == expected;
	case CssMediaCompare::Min: return actual >= expected;
	case CssMediaCompare::Max: return actual <= expected;
	case CssMediaCompare::Boolean: return actual > 0.0;
	}
	return false;
}

bool compiledMediaTermMatches(const CssMediaTerm &term)
{
	const double w = mediaLogicalWidth();
	const double h = mediaLogicalHeight();
	const double dpr = g_device_pixel_ratio > 0.0 ? g_device_pixel_ratio : 1.0;
	constexpr double mono = GEA_EMBEDDED_DISPLAY_MONOCHROME;
	switch (term.kind) {
	case CssMediaFeatureKind::AlwaysFalse:
		return false;
	case CssMediaFeatureKind::Orientation:
		if (term.orientation == 1) return h >= w;
		if (term.orientation == 2) return w > h;
		return false;
	case CssMediaFeatureKind::Monochrome:
		return compareMediaNumber(mono, term.compare, term.value);
	case CssMediaFeatureKind::Width:
		return compareMediaNumber(w, term.compare, term.value);
	case CssMediaFeatureKind::Height:
		return compareMediaNumber(h, term.compare, term.value);
	case CssMediaFeatureKind::AspectRatio:
		return compareMediaNumber(h != 0.0 ? w / h : 0.0, term.compare, term.value);
	case CssMediaFeatureKind::Resolution:
		return compareMediaNumber(dpr, term.compare, term.value);
	}
	return false;
}

bool compiledMediaQueryMatches(const CssMediaQueryPlan &query)
{
	if (!query.valid) return false;
	for (const auto &term : query.terms)
		if (!compiledMediaTermMatches(term)) return false;
	return true;
}

bool compiledMediaConditionMatches(std::uint16_t handle)
{
	const auto &plans = compiledMediaConditionPlans();
	if (handle >= plans.size()) return false;
	const auto &condition = plans[handle];
	for (const auto &query : condition.queries)
		if (compiledMediaQueryMatches(query)) return true;
	return false;
}

bool ruleMediaMatchesUncached(const CssRule &rule)
{
	if (rule.mediaPlan != kNoMediaConditionPlan && rule.mediaPlan < compiledMediaConditionPlans().size())
		return compiledMediaConditionMatches(rule.mediaPlan);
	return mediaConditionMatches(cssRuleTextForHandle(rule.mediaText));
}

#if GEA_CSS_PSEUDO_ELEMENTS
int findPseudoChild(int parent, CssRule::PseudoElement pseudo)
{
	const int16_t tag = pseudoTagId(pseudo);
	auto &state = treeState();
	if (parent < 0 || parent >= state.nodeCount) return -1;
	for (int child = state.nodes[parent].first_child; child >= 0; child = state.nodes[child].next_sibling) {
		if (state.nodes[child].tag_id == tag) return child;
	}
	return -1;
}

int firstNonPseudoChild(int parent)
{
	auto &state = treeState();
	if (parent < 0 || parent >= state.nodeCount) return -1;
	for (int child = state.nodes[parent].first_child; child >= 0; child = state.nodes[child].next_sibling) {
		if (!isGeneratedPseudoNode(state.nodes[child])) return child;
	}
	return -1;
}

bool nodeHasGeneratedPseudoChild(int parent)
{
	auto &state = treeState();
	if (parent < 0 || parent >= state.nodeCount) return false;
	for (int child = state.nodes[parent].first_child; child >= 0; child = state.nodes[child].next_sibling) {
		if (isGeneratedPseudoNode(state.nodes[child])) return true;
	}
	return false;
}

int ensurePseudoChild(int parent, CssRule::PseudoElement pseudo)
{
	int existing = findPseudoChild(parent, pseudo);
	if (existing >= 0) return existing;
	Tree &tree = Tree::instance();
	const int child = tree.createView();
	if (child < 0) return -1;
	tree.setTagName(child, pseudo == CssRule::PseudoElement::Before ? "::before" : "::after");
	if (pseudo == CssRule::PseudoElement::Before)
		tree.insertBefore(child, parent, firstNonPseudoChild(parent));
	else
		tree.setParent(child, parent);
	return child;
}

#endif

// The class-list proof also bounds cache keys. Unknown/overflow-capable apps
// retain the six-token fast key and the existing uncached fallback beyond it.
static constexpr std::size_t kRuleCandidateCacheClassCapacity =
    GEA_UI_CLASS_OVERFLOW ? 6 : std::min<std::size_t>(6, GEA_UI_CLASS_INLINE_TOKENS);

struct RuleCandidateSignature {
	CssAtomId classes[kRuleCandidateCacheClassCapacity]{};
	CssAtomId idAtom = kInvalidCssAtom;
	int16_t tagId = -1;
	std::uint8_t classCount = 0;
	bool root = false;
};

class RuleCandidateList {
public:
	std::size_t size() const { return inlineCount_ + spill_.size(); }
	bool empty() const { return size() == 0; }

	int &operator[](std::size_t index)
	{
		return index < inlineCount_ ? inline_[index] : spill_[index - inlineCount_];
	}

	const int &operator[](std::size_t index) const
	{
		return index < inlineCount_ ? inline_[index] : spill_[index - inlineCount_];
	}

	void clear()
	{
		for (std::size_t i = 0; i < inlineCount_; ++i) inline_[i] = 0;
		inlineCount_ = 0;
		spill_.clear();
	}

	void push_back(int rule)
	{
		if (inlineCount_ < kInlineCapacity) {
			inline_[inlineCount_++] = rule;
			return;
		}
		spill_.push_back(rule);
	}

private:
	static constexpr std::size_t kInlineCapacity =
	    static_cast<std::size_t>(GEA_CSS_RULE_CANDIDATE_INLINE_RULES);
	std::array<int, kInlineCapacity> inline_{};
	std::vector<int> spill_;
	std::size_t inlineCount_ = 0;
};

struct RuleCandidateCacheEntry {
	CssAtomId classes[kRuleCandidateCacheClassCapacity]{};
	CssAtomId idAtom = kInvalidCssAtom;
	int16_t tagId = -1;
	std::uint8_t classCount = 0;
	bool root = false;
	bool signatureLocal = false;
	RuleCandidateList rules;
};

void resetRuleCandidateCacheEntry(RuleCandidateCacheEntry &entry)
{
	for (CssAtomId &cls : entry.classes) cls = kInvalidCssAtom;
	entry.idAtom = kInvalidCssAtom;
	entry.tagId = -1;
	entry.classCount = 0;
	entry.root = false;
	entry.signatureLocal = false;
	entry.rules.clear();
}

class RuleCandidateCacheStore {
public:
	std::size_t size() const { return inlineCount_ + spill_.size(); }

	RuleCandidateCacheEntry &operator[](std::size_t index)
	{
		return index < inlineCount_ ? inline_[index] : spill_[index - inlineCount_];
	}

	const RuleCandidateCacheEntry &operator[](std::size_t index) const
	{
		return index < inlineCount_ ? inline_[index] : spill_[index - inlineCount_];
	}

	RuleCandidateCacheEntry &emplace_back()
	{
		if (inlineCount_ < kInlineCapacity) {
			RuleCandidateCacheEntry &entry = inline_[inlineCount_++];
			resetRuleCandidateCacheEntry(entry);
			return entry;
		}
		spill_.emplace_back();
		RuleCandidateCacheEntry &entry = spill_.back();
		resetRuleCandidateCacheEntry(entry);
		return entry;
	}

	RuleCandidateCacheEntry &back()
	{
		return spill_.empty() ? inline_[inlineCount_ - 1] : spill_.back();
	}

	void clear()
	{
		for (std::size_t i = 0; i < inlineCount_; ++i) resetRuleCandidateCacheEntry(inline_[i]);
		inlineCount_ = 0;
		spill_.clear();
	}

private:
	static constexpr std::size_t kInlineCapacity =
	    static_cast<std::size_t>(GEA_CSS_RULE_CANDIDATE_INLINE_CACHE_ENTRIES);
	std::array<RuleCandidateCacheEntry, kInlineCapacity> inline_{};
	std::vector<RuleCandidateCacheEntry> spill_;
	std::size_t inlineCount_ = 0;
};

void sortRuleCandidateSignatureClasses(RuleCandidateSignature &signature)
{
	for (std::uint8_t i = 1; i < signature.classCount; ++i) {
		const CssAtomId cls = signature.classes[i];
		std::uint8_t j = i;
		while (j > 0 && signature.classes[j - 1] > cls) {
			signature.classes[j] = signature.classes[j - 1];
			--j;
		}
		signature.classes[j] = cls;
	}
}

constexpr int kVirtualBackgroundSizeWrite = static_cast<int>(Property::Count);
constexpr int kVirtualGridTemplateColumnsWrite = kVirtualBackgroundSizeWrite + 1;
constexpr int kVirtualGridTemplateRowsWrite = kVirtualBackgroundSizeWrite + 2;
constexpr int kPropertyWriteWords = (kVirtualGridTemplateRowsWrite + 64) / 64;
struct PropertyWriteMask {
	std::array<std::uint64_t, kPropertyWriteWords> words{};
	bool empty() const { for (auto word : words) if (word) return false; return true; }
	void addIndex(int index) {
		if (index < 0 || index >= kPropertyWriteWords * 64) return;
		words[index / 64] |= std::uint64_t{1} << (index % 64);
	}
	void add(Property property) { addIndex(static_cast<int>(property)); }
	void addAll(const PropertyWriteMask &other) {
		for (int i = 0; i < kPropertyWriteWords; ++i) words[i] |= other.words[i];
	}
	bool containsAll(const PropertyWriteMask &other) const {
		for (int i = 0; i < kPropertyWriteWords; ++i) if (other.words[i] & ~words[i]) return false;
		return true;
	}
};
static_assert(kVirtualGridTemplateRowsWrite < kPropertyWriteWords * 64, "PropertyWriteMask virtual bits overflow");

constexpr std::uint16_t kNoCachedStyleApplyOp = 0xFFFFu;

bool ruleWriteMask(const CssRule &rule, PropertyWriteMask &mask);

// Ancestor key filter for a top-down subtree recompute (WebKit's
// SelectorFilter): a counting Bloom filter over the classes and tags of the
// ancestors of the node being restyled. A selector whose ancestor parts name a
// class or tag the filter lacks cannot match, so its ancestor walk is skipped.
// It answers only for a child of the last node on its chain, and any class or
// tag change switches it off until the walk that opened it ends.
class AncestorKeyFilter {
	static constexpr int kSlotBits = 9;

public:
	bool active() const { return active_; }
	bool covers(int node) const
	{
		return depth_ > 0 && !off_ && treeState().nodes[node].parent == chain_[depth_ - 1];
	}
	bool mayHave(unsigned slot) const { return counts_[slot] != 0; }
	// The chain class (SharedRulePlans) of the node on top, -1 for none.
	int topClass() const { return depth_ > 0 ? chainClass_[depth_ - 1] : -1; }
	// The class the plan build gave `node`, for when it goes on top.
	void noteClass(int node, int chainClass)
	{
		pendingNode_ = node;
		pendingClass_ = chainClass;
	}
	static unsigned slotForClass(CssAtomId cls) { return (static_cast<std::uint32_t>(cls) * 2654435761u) >> (32 - kSlotBits); }
	static unsigned slotForTag(int16_t tag)
	{
		return ((static_cast<std::uint32_t>(static_cast<std::uint16_t>(tag)) | 0x10000u) * 2654435761u) >> (32 - kSlotBits);
	}
	void invalidate()
	{
		if (active_) off_ = true;
	}

	// Opens the filter for a walk from `root`, holding root's ancestors.
	void begin(int root)
	{
		const auto &state = treeState();
		active_ = true;
		int ancestors[kMaxDepth];
		int count = 0;
		for (int a = state.nodes[root].parent; a >= 0 && a < state.nodeCount; a = state.nodes[a].parent) {
			if (count == kMaxDepth) {
				off_ = true;
				return;
			}
			ancestors[count++] = a;
		}
		while (count > 0) {
			const int ancestor = ancestors[--count];
			noteClass(ancestor, ancestorChainClass(ancestor));
			push(ancestor);
		}
	}
	void end()
	{
		std::memset(counts_, 0, sizeof counts_);
		depth_ = keyCount_ = 0;
		pendingNode_ = pendingClass_ = -1;
		active_ = off_ = false;
	}
	// Adds `node` on top of the chain. False when it did not enter (no pop).
	bool push(int node)
	{
		if (off_ || depth_ == kMaxDepth) {
			off_ = true;
			return false;
		}
		const auto &state = treeState();
		keyStart_[depth_] = static_cast<std::uint16_t>(keyCount_);
		chainClass_[depth_] = static_cast<std::int16_t>(pendingNode_ == node ? pendingClass_ : -1);
		chain_[depth_++] = node;
		const NodeClassList &classes = state.classLists[node];
		for (std::size_t i = 0, n = classes.size(); i < n; ++i) add(slotForClass(classes.at(i)));
		add(slotForTag(state.nodes[node].tag_id));
		return true;
	}
	void pop()
	{
		--depth_;
		while (keyCount_ > keyStart_[depth_]) {
			const unsigned slot = keys_[--keyCount_];
			if (counts_[slot] != 255) --counts_[slot];
		}
	}

private:
	static constexpr int kMaxDepth = 64;
	static constexpr int kMaxKeys = 512;
	// A saturated counter never comes down: it can only answer "maybe".
	void add(unsigned slot)
	{
		if (keyCount_ == kMaxKeys) {
			off_ = true;
			return;
		}
		keys_[keyCount_++] = static_cast<std::uint16_t>(slot);
		if (counts_[slot] != 255) ++counts_[slot];
	}

	std::uint8_t counts_[1 << kSlotBits] = {};
	std::uint16_t keys_[kMaxKeys];
	std::uint16_t keyStart_[kMaxDepth];
	std::int16_t chainClass_[kMaxDepth];
	int chain_[kMaxDepth];
	int pendingNode_ = -1;
	int pendingClass_ = -1;
	int ancestorChainClass(int node) const;
	int depth_ = 0;
	int keyCount_ = 0;
	bool active_ = false;
	bool off_ = false;
};

AncestorKeyFilter g_ancestorFilter;

constexpr std::uint8_t kRuleSamePlanNext = 1;
constexpr std::uint8_t kRuleSignatureLocal = 2;
// The match depends only on the node's and its ancestors' classes, tag, id
// and root-ness: no :first-child, :last-child, :hover or sibling combinator.
constexpr std::uint8_t kRuleChainLocal = 4;
bool selectorRuleIsSignatureLocal(const CssRule &rule);

// Rule-matching index. A full class-style recompute is O(nodes x rules), and
// with a large stylesheet (the weather app registers ~686 rules) scanning every
// rule for every node dominates mount/recompute time. The index buckets rules by
// their selector key (class name / element tag) so a node only examines the rules
// that could apply to it (its classes + its tag) plus the complex-selector rules
// (which must always be checked via selectorMatchesNode). Candidates are emitted
// in cascade order: specificity first, then source order for ties.
// pseudoElement is NOT filtered here — each caller filters for the pseudo it wants.
struct RuleIndex {
#if GEA_EMBEDDED_UI_STATE_DYNAMIC_INIT
	// Runtime initialization keeps the nonzero sentinels out of .data (see
	// state_init.h); noinline stops the compiler folding them back in.
	__attribute__((noinline)) RuleIndex() { valid = false; }
#endif

	DenseRuleBuckets byClass;
	DenseRuleBuckets byTag;
	// Complex (Selector-type) rules, bucketed by their RIGHTMOST simple selector's
	// primary key: a node can only match the full selector if it matches the
	// rightmost part, so a node only needs to test rules keyed by its own id,
	// classes, tag, or root-ness (plus selAlways for universal rightmosts).
	// selectorMatchesNode
	// still verifies the ancestor chain. This is what makes a near-root class change
	// (theme switch) cheap: a node tests ~its-own rules, not all ~136 selector rules.
	DenseRuleBuckets selById;
	DenseRuleBuckets selByClass;
	DenseRuleBuckets selByTag;
	std::vector<int> selRoot;
	std::vector<int> selAlways;
#if GEA_CSS_ANIMATIONS
	std::vector<int> animationRules;  // rules with property == "animation" (any selector type)
#endif
	RuleCandidateCacheStore candidateCache;
	// Classes/tags that appear in a NON-rightmost simple selector of any complex rule
	// (i.e. as an ancestor matcher, like `.theme-night` in `.theme-night .icon`).
	// Used by the incremental recompute: a node whose class change touches one of
	// these keys may alter its DESCENDANTS' selector matches, so its subtree must be
	// recomputed in full — a custom-prop/inheritance diff alone wouldn't catch it.
	DenseIdSet ancestorClasses;
	DenseIdSet ancestorTags;
	// The same for parts joined by + or ~, which match an earlier sibling: a
	// change to one of these keys restyles the siblings after the node.
	DenseIdSet siblingClasses;
	DenseIdSet siblingTags;
	// Ids some selector names. Any other id cannot affect a match, so the
	// candidate signature leaves it out and same-shaped nodes share entries.
	DenseIdSet referencedIds;
	bool hasSiblingRules = false;
	// CSS specificity per rule (indexed by rule index), packed as
	// ids*10000 + (classes+pseudo-classes)*100 + (elements+pseudo-elements). Used to
	// order the cascade: a more-specific rule wins over a less-specific one
	// regardless of source order (real CSS), instead of pure source-order last-wins.
	std::vector<int> specificity;
	std::vector<PropertyWriteMask> writeMasks;
	std::vector<std::uint16_t> styleOps;
	// Scratch used while building an active rule plan. Reused across nodes so the
	// hot path avoids allocating a set just to remove rules reached through more
	// than one selector key. Serial 0 means "not seen".
	std::vector<std::uint16_t> candidateSeen;
	std::uint16_t candidateSerial = 0;
	// Selector matches of the node whose rule plan is being built, by selector
	// plan: every declaration of a rule block is its own rule sharing one plan,
	// and each used to walk the ancestor chain again. A result holds while its
	// serial equals planSerial, which every plan build advances.
	struct PlanMatch {
		std::uint16_t serial;
		std::uint8_t result;
	};
	std::vector<PlanMatch> planMatch;
	std::uint16_t planSerial = 0;
	// The ancestor key filter answers for that node (AncestorKeyFilter), and
	// the filter slots each plan's ancestor parts need: planKeySlots from
	// planKeyBegin[plan] to planKeyBegin[plan + 1].
	bool planFiltered = false;
	// Every candidate of the plan being built was chain-local (kRuleChainLocal).
	bool planChainLocal = true;
	std::vector<std::uint32_t> planKeyBegin;
	std::vector<std::uint16_t> planKeySlots;
	// Per rule: kRuleSamePlanNext (the next rule is the next declaration of
	// the same selector block, so a selector that rejects one rejects both),
	// kRuleSignatureLocal (selectorRuleIsSignatureLocal) and kRuleChainLocal.
	std::vector<std::uint8_t> ruleFlags;
	// Media-query results are viewport-global. Cache one active bit per rule so a
	// recompute over many nodes does not re-evaluate the same @media expressions.
	std::vector<std::uint8_t> mediaMatches;
	int mediaWidth = -1;
	int mediaHeight = -1;
	int mediaDprMilli = -1;
	bool hasMediaConditions = false;
	bool hasPseudoElementRules = false;
	bool hasHoverRules = false;
	bool mediaCacheValid = false;
	bool valid = false;
};

RuleIndex g_ruleIndex;

std::size_t &ruleCandidateCacheLastHit()
{
	static std::size_t index = static_cast<std::size_t>(-1);
	return index;
}

void clearActiveRulePlanCache();
void clearCachedStyleApplyOps();
std::uint16_t cachedStyleApplyOpForCompiledValue(const CssCompiledValue *compiled);

// CSS specificity of a single rule's selector. Class -> one class; Element -> one
// element; a complex Selector sums its parts (each compound contributes its
// classes/ids/pseudo-classes/tag). Pseudo-elements (::before/::after) add an
// element-level unit. Inline styles and UA defaults are applied outside the
// cascade loop, so they keep their natural (highest / lowest) priority.
int computeRuleSpecificity(const CssRule &rule)
{
	int ids = 0, classes = 0, elements = 0;
	switch (rule.selectorType) {
	case CssRule::SelectorType::Class:
		classes = 1;
		break;
	case CssRule::SelectorType::Element:
		elements = 1;
		break;
	case CssRule::SelectorType::Selector: {
		const SelectorPlan *plan = selectorPlanForHandle(rule.selectorPlan);
		if (plan) return plan->specificity +
		                  ((rule.pseudoElement == CssRule::PseudoElement::Before ||
		                    rule.pseudoElement == CssRule::PseudoElement::After ||
		                    rule.pseudoElement == CssRule::PseudoElement::FirstLine) ? 1 : 0);
		break;
	}
	}
	if (rule.pseudoElement == CssRule::PseudoElement::Before ||
	    rule.pseudoElement == CssRule::PseudoElement::After ||
	    rule.pseudoElement == CssRule::PseudoElement::FirstLine)
		elements += 1;
	return ids * 10000 + classes * 100 + elements;
}

void invalidateRuleIndex()
{
	g_ruleIndex.valid = false;
}

void rebuildRuleIndexIfNeeded()
{
	if (g_ruleIndex.valid) return;
	g_ruleIndex.byClass.clear();
	g_ruleIndex.byTag.clear();
	g_ruleIndex.selById.clear();
	g_ruleIndex.selByClass.clear();
	g_ruleIndex.selByTag.clear();
	g_ruleIndex.selRoot.clear();
	g_ruleIndex.selAlways.clear();
#if GEA_CSS_ANIMATIONS
	g_ruleIndex.animationRules.clear();
#endif
	g_ruleIndex.candidateCache.clear();
	ruleCandidateCacheLastHit() = static_cast<std::size_t>(-1);
	clearActiveRulePlanCache();
	clearCachedStyleApplyOps();
	g_ruleIndex.ancestorClasses.clear();
	g_ruleIndex.ancestorTags.clear();
	g_ruleIndex.siblingClasses.clear();
	g_ruleIndex.siblingTags.clear();
	g_ruleIndex.referencedIds.clear();
	g_ruleIndex.hasSiblingRules = false;
	const auto &list = rules();
	g_ruleIndex.specificity.assign(list.size(), 0);
	g_ruleIndex.writeMasks.assign(list.size(), {});
	g_ruleIndex.styleOps.assign(list.size(), kNoCachedStyleApplyOp);
	g_ruleIndex.candidateSeen.assign(list.size(), 0);
	g_ruleIndex.candidateSerial = 0;
	g_ruleIndex.planMatch.assign(selectorPlans().size(), {0, 0});
	g_ruleIndex.planSerial = 0;
	g_ruleIndex.mediaMatches.assign(list.size(), 0);
	g_ruleIndex.hasMediaConditions = false;
	g_ruleIndex.hasPseudoElementRules = false;
	g_ruleIndex.hasHoverRules = false;
	g_ruleIndex.mediaCacheValid = false;
	for (int i = 0; i < static_cast<int>(list.size()); ++i) {
		g_ruleIndex.specificity[i] = computeRuleSpecificity(list[i]);
		PropertyWriteMask writeMask;
		if (ruleWriteMask(list[i], writeMask))
			g_ruleIndex.writeMasks[static_cast<std::size_t>(i)] = writeMask;
		g_ruleIndex.styleOps[static_cast<std::size_t>(i)] =
		    cachedStyleApplyOpForCompiledValue(compiledCssValueForHandle(list[i].compiledValue));
		switch (list[i].selectorType) {
		case CssRule::SelectorType::Class:
			if (list[i].selectorAtom != kInvalidCssAtom) g_ruleIndex.byClass.add(list[i].selectorAtom, i);
			break;
		case CssRule::SelectorType::Element:
			if (list[i].selectorTagId >= 0) g_ruleIndex.byTag.add(list[i].selectorTagId, i);
			break;
		case CssRule::SelectorType::Selector: {
			// Key by the rightmost simple selector's first class, else its tag, else
			// "always" (:root / universal / pseudo-only) — the node must match the
			// rightmost for the whole selector to match.
			const SelectorPlan *plan = selectorPlanForHandle(list[i].selectorPlan);
			if (plan && plan->valid) for (std::size_t p = 0; p < plan->parts.size(); ++p)
				if (plan->parts.at(p).simple.wantsHover) g_ruleIndex.hasHoverRules = true;
			if (!plan || !plan->valid || plan->parts.empty()) {
				g_ruleIndex.selAlways.push_back(i);
			} else {
				if (plan->rightmostId != kInvalidCssAtom)
					g_ruleIndex.selById.add(plan->rightmostId, i);
				else if (plan->rightmostClass != kInvalidCssAtom)
					g_ruleIndex.selByClass.add(plan->rightmostClass, i);
				else if (plan->rightmostTag >= 0)
					g_ruleIndex.selByTag.add(plan->rightmostTag, i);
				else if (plan->rightmostRoot)
					g_ruleIndex.selRoot.push_back(i);
				else g_ruleIndex.selAlways.push_back(i);
				// Every non-rightmost simple selector is an ancestor matcher: record its
				// classes/tag so the incremental recompute can detect when a node's class
				// change could flip a descendant's match.
				for (std::size_t ancestor = 0, count = plan->ancestorClasses.size(); ancestor < count; ++ancestor) {
					const CssAtomId cls = plan->ancestorClasses.at(ancestor);
					if (cls != kInvalidCssAtom) g_ruleIndex.ancestorClasses.insert(cls);
				}
				for (std::size_t ancestor = 0, count = plan->ancestorTags.size(); ancestor < count; ++ancestor) {
					const int16_t tag = plan->ancestorTags.at(ancestor);
					if (tag >= 0) g_ruleIndex.ancestorTags.insert(tag);
				}
				for (std::size_t p = 0; p < plan->parts.size(); ++p) {
					if (plan->parts.at(p).sibling) g_ruleIndex.hasSiblingRules = true;
					if (plan->parts.at(p).simple.idAtom != kInvalidCssAtom) g_ruleIndex.referencedIds.insert(plan->parts.at(p).simple.idAtom);
				}
				for (std::size_t sibling = 0, count = plan->siblingClasses.size(); sibling < count; ++sibling)
					g_ruleIndex.siblingClasses.insert(plan->siblingClasses.at(sibling));
				for (std::size_t sibling = 0, count = plan->siblingTags.size(); sibling < count; ++sibling)
					g_ruleIndex.siblingTags.insert(plan->siblingTags.at(sibling));
			}
			break;
		}
		}
		if (list[i].mediaPlan != kNoMediaConditionPlan || list[i].mediaText != kNoCssRuleText)
			g_ruleIndex.hasMediaConditions = true;
		if (list[i].pseudoElement == CssRule::PseudoElement::Before ||
		    list[i].pseudoElement == CssRule::PseudoElement::After ||
		    list[i].pseudoElement == CssRule::PseudoElement::FirstLine)
			g_ruleIndex.hasPseudoElementRules = true;
#if GEA_CSS_ANIMATIONS
		if (list[i].propertyKind == CssRuleProperty::Animation) g_ruleIndex.animationRules.push_back(i);
#endif
	}
	g_ruleIndex.ruleFlags.assign(list.size(), 0);
	for (std::size_t i = 0; i < list.size(); ++i) {
		std::uint8_t flags = selectorRuleIsSignatureLocal(list[i]) ? kRuleSignatureLocal : 0;
		bool chainLocal = true;
		if (list[i].selectorType == CssRule::SelectorType::Selector) {
			if (const SelectorPlan *plan = selectorPlanForHandle(list[i].selectorPlan)) {
				for (std::size_t p = 0; chainLocal && p < plan->parts.size(); ++p) {
					const SelectorPart &part = plan->parts.at(p);
					chainLocal = !part.sibling && !part.simple.wantsFirstChild && !part.simple.wantsLastChild && !part.simple.wantsHover;
				}
			}
		}
		if (chainLocal) flags |= kRuleChainLocal;
		if (i + 1 < list.size() && list[i].selectorType == CssRule::SelectorType::Selector &&
		    list[i + 1].selectorType == CssRule::SelectorType::Selector && list[i].selectorPlan != kNoSelectorPlan &&
		    list[i].selectorPlan == list[i + 1].selectorPlan)
			flags |= kRuleSamePlanNext;
		g_ruleIndex.ruleFlags[i] = flags;
	}
	const auto &plans = selectorPlans();
	g_ruleIndex.planKeyBegin.assign(plans.size() + 1, 0);
	g_ruleIndex.planKeySlots.clear();
	for (std::size_t p = 0; p < plans.size(); ++p) {
		g_ruleIndex.planKeyBegin[p] = static_cast<std::uint32_t>(g_ruleIndex.planKeySlots.size());
		for (std::size_t i = 0, n = plans[p].ancestorClasses.size(); i < n; ++i)
			g_ruleIndex.planKeySlots.push_back(AncestorKeyFilter::slotForClass(plans[p].ancestorClasses.at(i)));
		for (std::size_t i = 0, n = plans[p].ancestorTags.size(); i < n; ++i)
			g_ruleIndex.planKeySlots.push_back(AncestorKeyFilter::slotForTag(plans[p].ancestorTags.at(i)));
	}
	g_ruleIndex.planKeyBegin[plans.size()] = static_cast<std::uint32_t>(g_ruleIndex.planKeySlots.size());
	g_ruleIndex.byClass.finalize();
	g_ruleIndex.byTag.finalize();
	g_ruleIndex.selById.finalize();
	g_ruleIndex.selByClass.finalize();
	g_ruleIndex.selByTag.finalize();
	g_ruleIndex.valid = true;
}

int mediaDprMilliKey()
{
	const double dpr = g_device_pixel_ratio > 0.0 ? g_device_pixel_ratio : 1.0;
	return static_cast<int>(std::llround(dpr * 1000.0));
}

void rebuildRuleMediaCacheIfNeeded()
{
	rebuildRuleIndexIfNeeded();
	if (!g_ruleIndex.hasMediaConditions) return;
	const int dpr = mediaDprMilliKey();
	if (g_ruleIndex.mediaCacheValid &&
	    g_ruleIndex.mediaWidth == g_viewport_width &&
	    g_ruleIndex.mediaHeight == g_viewport_height &&
	    g_ruleIndex.mediaDprMilli == dpr)
		return;
	const auto &list = rules();
	if (g_ruleIndex.mediaMatches.size() != list.size())
		g_ruleIndex.mediaMatches.assign(list.size(), 0);
	for (int i = 0; i < static_cast<int>(list.size()); ++i)
		g_ruleIndex.mediaMatches[static_cast<std::size_t>(i)] =
		    ruleMediaMatchesUncached(list[static_cast<std::size_t>(i)]) ? 1u : 0u;
	clearActiveRulePlanCache();
	g_ruleIndex.mediaWidth = g_viewport_width;
	g_ruleIndex.mediaHeight = g_viewport_height;
	g_ruleIndex.mediaDprMilli = dpr;
	g_ruleIndex.mediaCacheValid = true;
}

bool ruleMediaMatchesIndex(int ruleIndex)
{
	rebuildRuleIndexIfNeeded();
	if (!g_ruleIndex.hasMediaConditions) return true;
	rebuildRuleMediaCacheIfNeeded();
	if (ruleIndex < 0 || static_cast<std::size_t>(ruleIndex) >= g_ruleIndex.mediaMatches.size()) return false;
	return g_ruleIndex.mediaMatches[static_cast<std::size_t>(ruleIndex)] != 0;
}

void nextPlanMatchSerial()
{
	std::uint16_t next = static_cast<std::uint16_t>(g_ruleIndex.planSerial + 1u);
	if (next == 0) {
		for (RuleIndex::PlanMatch &memo : g_ruleIndex.planMatch) memo.serial = 0;
		next = 1;
	}
	g_ruleIndex.planSerial = next;
}

// selectorMatchesNode for the node of the current plan build, once per plan.
bool selectorMatchesPlanNode(const CssRule &rule, int node)
{
	const std::size_t handle = rule.selectorPlan;
	if (handle + 1 >= g_ruleIndex.planKeyBegin.size()) return selectorMatchesNode(rule, node);
	RuleIndex::PlanMatch &memo = g_ruleIndex.planMatch[handle];
	if (memo.serial != g_ruleIndex.planSerial) {
		memo.serial = g_ruleIndex.planSerial;
		bool matches = true;
		if (g_ruleIndex.planFiltered) {
			for (std::uint32_t k = g_ruleIndex.planKeyBegin[handle], end = g_ruleIndex.planKeyBegin[handle + 1]; matches && k < end; ++k)
				matches = g_ancestorFilter.mayHave(g_ruleIndex.planKeySlots[k]);
		}
		memo.result = matches && selectorMatchesNode(rule, node) ? 1u : 0u;
	}
	return memo.result != 0;
}

std::uint16_t nextCandidateCollectSerial()
{
	std::uint16_t next = static_cast<std::uint16_t>(g_ruleIndex.candidateSerial + 1u);
	if (next == 0) {
		std::fill(g_ruleIndex.candidateSeen.begin(), g_ruleIndex.candidateSeen.end(), 0);
		next = 1;
	}
	g_ruleIndex.candidateSerial = next;
	return next;
}

CssAtomId nodeIdAttributeAtom(int node)
{
	const NodeRareData *rd = rareDataFor(node);
	return rd ? rd->attributes.idAtom : kInvalidCssAtom;
}

enum ActiveRuleBucket : std::uint8_t {
#if GEA_CSS_CUSTOM_PROPERTIES
	kActiveMainCustom,
#endif
	kActiveMainRule,
#if GEA_CSS_PSEUDO_ELEMENTS
#if GEA_CSS_CUSTOM_PROPERTIES
	kActiveBeforeCustom,
#endif
	kActiveBeforeRule,
#if GEA_CSS_CUSTOM_PROPERTIES
	kActiveAfterCustom,
#endif
	kActiveAfterRule,
#endif
#if GEA_CSS_FIRST_LINE
#if GEA_CSS_CUSTOM_PROPERTIES
	kActiveFirstLineCustom,
#endif
	kActiveFirstLineRule,
#endif
#if GEA_CSS_ANIMATIONS
	kActiveAnimation,
	kActiveMotion,
#endif
	kActiveRuleBucketCount
};

#if !GEA_CSS_CUSTOM_PROPERTIES
// Bucket readers already treat negative IDs as empty. Keep that contract
// without reserving a bucket, count or offset for an absent CSS feature.
static constexpr int kActiveMainCustom = -1;
#if GEA_CSS_PSEUDO_ELEMENTS
static constexpr int kActiveBeforeCustom = -1;
static constexpr int kActiveAfterCustom = -1;
#endif
#if GEA_CSS_FIRST_LINE
static constexpr int kActiveFirstLineCustom = -1;
#endif
#endif

struct ActiveRulePlanCacheEntry;

struct ActiveRulePlan {
	struct Bucket {
		static constexpr std::size_t kInlineRuleCapacity = 24;
		int inlineRules[kInlineRuleCapacity];
		int *spillRules = nullptr;
		std::size_t spillCount = 0;
		std::size_t spillCapacity = 0;
		std::uint8_t count = 0;
		bool spilled = false;

		~Bucket()
		{
			delete[] spillRules;
		}

		void clear()
		{
			if (spilled)
				spillCount = 0;
			else
				count = 0;
		}

			std::size_t size() const { return spilled ? spillCount : count; }
			bool empty() const { return size() == 0; }
			const int *data() const { return spilled ? spillRules : inlineRules; }

			void push(int rule)
		{
			if (!spilled && count < kInlineRuleCapacity) {
				inlineRules[count++] = rule;
				return;
			}
			if (!spilled) {
				spillCapacity = kInlineRuleCapacity * 2;
				spillRules = new int[spillCapacity];
				for (std::size_t i = 0; i < count; ++i)
					spillRules[i] = inlineRules[i];
				spillCount = count;
				spilled = true;
			}
			if (spillCount >= spillCapacity) {
				const std::size_t nextCapacity = spillCapacity ? spillCapacity * 2 : kInlineRuleCapacity * 2;
				int *next = new int[nextCapacity];
				for (std::size_t i = 0; i < spillCount; ++i)
					next[i] = spillRules[i];
				delete[] spillRules;
				spillRules = next;
				spillCapacity = nextCapacity;
			}
			spillRules[spillCount++] = rule;
		}

		int at(std::size_t index) const
		{
			return spilled ? spillRules[index] : inlineRules[index];
		}

		void set(std::size_t index, int rule)
		{
			if (spilled)
				spillRules[index] = rule;
			else
				inlineRules[index] = rule;
		}
	};

	Bucket buckets[kActiveRuleBucketCount];
	const ActiveRulePlanCacheEntry *cachedEntry = nullptr;

	void clear()
	{
		cachedEntry = nullptr;
		for (auto &bucket : buckets) bucket.clear();
	}

	bool has(int bucket) const;

	void push(int bucket, int rule)
	{
		if (bucket < 0 || bucket >= kActiveRuleBucketCount) return;
		cachedEntry = nullptr;
		buckets[bucket].push(rule);
	}
};

int activeRuleBucketFor(const CssRule &rule);

constexpr std::uint16_t kNoCachedRuleIndex = 0xFFFFu;
constexpr std::uint8_t kCachedStyleApplyOpPropertyCapacity = 4;
constexpr std::uint8_t kCachedTransformValueCount = 11;
constexpr std::uint8_t kActiveRulePlanCacheRuleCapacity = 96;

enum class CachedStyleApplyOpKind : std::uint8_t {
	DirectProperties,
	Noop,
	Transform,
	CompiledTransform,
	Color,
	ColorVar,
	Background,
	StaticBackground,
	BackgroundSize,
	RuntimeLength,
	RuntimeSize,
	RuntimePositionOffset,
	RuntimeBackgroundSize,
	RuntimeFlex,
	RuntimeFlexBasis,
	RuntimeBorderShorthand,
	RuntimeBorderSideShorthand,
	RuntimeFilterBlur,
	RuntimeLineHeight,
	CompiledLength,
	CompiledSize,
	CompiledPositionOffset,
	CompiledBox,
	CompiledBackgroundSize,
	CompiledFlex,
	CompiledFlexBasis,
	CompiledBorderShorthand,
	CompiledBorderSideShorthand,
	CompiledBorderRadius,
	CompiledFilterBlur,
	CompiledBoxShadow,
	CompiledLineHeight,
	GridTemplate
};

struct CachedStyleApplyOp {
	CachedStyleApplyOpKind kind = CachedStyleApplyOpKind::DirectProperties;
	std::uint8_t propertyCount = 0;
	std::uint8_t declaration = 0;
	std::uint8_t borderRelief = 0;
	std::uint8_t properties[kCachedStyleApplyOpPropertyCapacity]{};
	std::int32_t values[kCachedStyleApplyOpPropertyCapacity]{};
#if GEA_CSS_TRANSFORMS
	std::int16_t transform[kCachedTransformValueCount]{};
#else
	static constexpr std::int16_t transform[kCachedTransformValueCount]{};
#endif
};

class CachedStyleApplyOpStore {
public:
	std::size_t size() const { return inlineCount_ + spill_.size(); }

	CachedStyleApplyOp &operator[](std::size_t index)
	{
		return index < inlineCount_ ? inline_[index] : spill_[index - inlineCount_];
	}

	const CachedStyleApplyOp &operator[](std::size_t index) const
	{
		return index < inlineCount_ ? inline_[index] : spill_[index - inlineCount_];
	}

	void push_back(const CachedStyleApplyOp &op)
	{
		if (inlineCount_ < kInlineCapacity) {
			inline_[inlineCount_++] = op;
			return;
		}
		spill_.push_back(op);
	}

	void clear()
	{
		for (std::size_t i = 0; i < inlineCount_; ++i) inline_[i] = CachedStyleApplyOp{};
		inlineCount_ = 0;
		spill_.clear();
	}

private:
	static constexpr std::size_t kInlineCapacity =
	    static_cast<std::size_t>(GEA_CSS_CACHED_STYLE_APPLY_INLINE_OPS);
	std::array<CachedStyleApplyOp, kInlineCapacity> inline_{};
	std::vector<CachedStyleApplyOp> spill_;
	std::size_t inlineCount_ = 0;
};

struct CachedRuleApply {
	std::uint16_t styleOp = kNoCachedStyleApplyOp;
	std::uint16_t ruleIndex = kNoCachedRuleIndex;
	std::uint16_t compiledValue = kNoCompiledCssValue;
};

struct ActiveRulePlanCacheEntry {
#if GEA_EMBEDDED_UI_STATE_DYNAMIC_INIT
	CssAtomId classes[kRuleCandidateCacheClassCapacity];
	CssAtomId idAtom;
	int16_t tagId;
	std::uint8_t classCount;
	bool root;
	std::uint8_t bucketCounts[kActiveRuleBucketCount];
	std::uint8_t bucketOffsets[kActiveRuleBucketCount];
	CachedRuleApply rules[kActiveRulePlanCacheRuleCapacity];

	// Runtime initialization keeps the nonzero sentinels out of .data (see
	// state_init.h). Defined below resetActiveRulePlanCacheEntry, which it uses.
	ActiveRulePlanCacheEntry();
#else
	CssAtomId classes[kRuleCandidateCacheClassCapacity]{};
	CssAtomId idAtom = kInvalidCssAtom;
	int16_t tagId = -1;
	std::uint8_t classCount = 0;
	bool root = false;
	std::uint8_t bucketCounts[kActiveRuleBucketCount]{};
	std::uint8_t bucketOffsets[kActiveRuleBucketCount]{};
	CachedRuleApply rules[kActiveRulePlanCacheRuleCapacity]{};
#endif
};

void resetActiveRulePlanCacheEntry(ActiveRulePlanCacheEntry &entry)
{
	for (CssAtomId &cls : entry.classes) cls = kInvalidCssAtom;
	entry.idAtom = kInvalidCssAtom;
	entry.tagId = -1;
	entry.classCount = 0;
	entry.root = false;
	for (std::uint8_t &count : entry.bucketCounts) count = 0;
	for (std::uint8_t &offset : entry.bucketOffsets) offset = 0;
	for (CachedRuleApply &rule : entry.rules) {
		rule.styleOp = kNoCachedStyleApplyOp;
		rule.ruleIndex = kNoCachedRuleIndex;
		rule.compiledValue = kNoCompiledCssValue;
	}
}

#if GEA_EMBEDDED_UI_STATE_DYNAMIC_INIT
// noinline stops the compiler folding the reset back into a .data image.
__attribute__((noinline)) ActiveRulePlanCacheEntry::ActiveRulePlanCacheEntry()
{
	resetActiveRulePlanCacheEntry(*this);
}
#endif

// Entries past the inline array live in fixed-size chunks allocated with a
// nothrow new. A cache must never abort the device: when a chunk cannot be
// allocated, tryEmplaceBack returns null and the plan simply goes uncached.
// Chunks also avoid the doubling reallocation of a vector, which needed one
// contiguous block of up to ~38 KB at boot on boards with fragmented heaps.
class ActiveRulePlanCacheStore {
public:
	static constexpr std::size_t kCapacityLimit = 64;

	std::size_t size() const { return inlineCount_ + spillCount_; }

	ActiveRulePlanCacheEntry &operator[](std::size_t index)
	{
		return index < inlineCount_ ? inline_[index] : spillAt(index - inlineCount_);
	}

	const ActiveRulePlanCacheEntry &operator[](std::size_t index) const
	{
		return index < inlineCount_ ? inline_[index] : spillAt(index - inlineCount_);
	}

	ActiveRulePlanCacheEntry *tryEmplaceBack()
	{
		if (inlineCount_ < kInlineCapacity) {
			ActiveRulePlanCacheEntry &entry = inline_[inlineCount_++];
			resetActiveRulePlanCacheEntry(entry);
			return &entry;
		}
		const std::size_t chunk = spillCount_ / kChunkEntries;
		if (chunk >= kMaxChunks) return nullptr;
		if (!chunks_[chunk]) {
			chunks_[chunk] = new (std::nothrow) ActiveRulePlanCacheEntry[kChunkEntries];
			if (!chunks_[chunk]) return nullptr;
		}
		ActiveRulePlanCacheEntry &entry = spillAt(spillCount_++);
		resetActiveRulePlanCacheEntry(entry);
		return &entry;
	}

	void pop_back()
	{
		if (spillCount_) {
			resetActiveRulePlanCacheEntry(spillAt(--spillCount_));
			return;
		}
		if (inlineCount_ == 0) return;
		resetActiveRulePlanCacheEntry(inline_[--inlineCount_]);
	}

	void clear()
	{
		for (std::size_t i = 0; i < inlineCount_; ++i) resetActiveRulePlanCacheEntry(inline_[i]);
		for (std::size_t i = 0; i < spillCount_; ++i) resetActiveRulePlanCacheEntry(spillAt(i));
		inlineCount_ = 0;
		spillCount_ = 0;
	}

	// clear() keeps the spill chunks for the next plans; release() frees them.
	void release()
	{
		clear();
		for (ActiveRulePlanCacheEntry *&chunk : chunks_) {
			delete[] chunk;
			chunk = nullptr;
		}
	}

private:
	static constexpr std::size_t kInlineCapacity =
	    static_cast<std::size_t>(GEA_CSS_ACTIVE_RULE_PLAN_INLINE_CACHE_ENTRIES);
	static constexpr std::size_t kChunkEntries = 8;
	static constexpr std::size_t kMaxChunks =
	    kCapacityLimit > kInlineCapacity ? (kCapacityLimit - kInlineCapacity + kChunkEntries - 1) / kChunkEntries : 0;

	ActiveRulePlanCacheEntry &spillAt(std::size_t i) { return chunks_[i / kChunkEntries][i % kChunkEntries]; }
	const ActiveRulePlanCacheEntry &spillAt(std::size_t i) const { return chunks_[i / kChunkEntries][i % kChunkEntries]; }

	std::array<ActiveRulePlanCacheEntry, kInlineCapacity> inline_{};
	std::array<ActiveRulePlanCacheEntry *, (kMaxChunks ? kMaxChunks : 1)> chunks_{};
	std::size_t inlineCount_ = 0;
	std::size_t spillCount_ = 0;
};

ActiveRulePlanCacheStore &activeRulePlanCache()
{
	static ActiveRulePlanCacheStore cache;
	return cache;
}

std::size_t &activeRulePlanCacheLastHit()
{
	static std::size_t index = static_cast<std::size_t>(-1);
	return index;
}

CachedStyleApplyOpStore &cachedStyleApplyOps()
{
	static CachedStyleApplyOpStore ops;
	return ops;
}

void clearCachedStyleApplyOps()
{
	cachedStyleApplyOps().clear();
}

void clearActiveRulePlanCache()
{
	activeRulePlanCache().clear();
	activeRulePlanCacheLastHit() = static_cast<std::size_t>(-1);
}

bool activeRulePlanCacheEntryMatches(const ActiveRulePlanCacheEntry &entry,
                                     const RuleCandidateSignature &signature)
{
	if (entry.idAtom != signature.idAtom ||
	    entry.tagId != signature.tagId ||
	    entry.classCount != signature.classCount ||
	    entry.root != signature.root)
		return false;
	for (std::size_t i = 0; i < signature.classCount; ++i)
		if (entry.classes[i] != signature.classes[i]) return false;
	return true;
}

const ActiveRulePlanCacheEntry *cachedActiveRulePlanForSignature(const RuleCandidateSignature &signature)
{
	const auto &cache = activeRulePlanCache();
	std::size_t &lastHit = activeRulePlanCacheLastHit();
	if (lastHit < cache.size() && activeRulePlanCacheEntryMatches(cache[lastHit], signature))
		return &cache[lastHit];
	for (std::size_t i = 0; i < cache.size(); ++i) {
		if (!activeRulePlanCacheEntryMatches(cache[i], signature)) continue;
		lastHit = i;
		return &cache[i];
	}
	return nullptr;
}

void setActiveRulePlanFromCache(ActiveRulePlan &plan, const ActiveRulePlanCacheEntry &entry)
{
	plan.clear();
	plan.cachedEntry = &entry;
}

std::size_t activeRulePlanBucketSize(const ActiveRulePlan &plan, int bucket)
{
	if (bucket < 0 || bucket >= kActiveRuleBucketCount) return 0;
	if (plan.cachedEntry) return plan.cachedEntry->bucketCounts[bucket];
	return plan.buckets[bucket].size();
}

bool ActiveRulePlan::has(int bucket) const
{
	return activeRulePlanBucketSize(*this, bucket) != 0;
}

DenseRuleBucketSpan activeRulePlanBucketSpan(const ActiveRulePlan &plan, int bucket)
{
	if (bucket < 0 || bucket >= kActiveRuleBucketCount) return {};
	if (plan.cachedEntry) return {};
	const ActiveRulePlan::Bucket &local = plan.buckets[bucket];
	const std::size_t count = local.size();
	return count == 0 ? DenseRuleBucketSpan{} : DenseRuleBucketSpan{local.data(), count};
}

struct CachedRuleApplyBucketSpan {
	const CachedRuleApply *data = nullptr;
	std::size_t count = 0;
};

CachedRuleApplyBucketSpan activeRulePlanCachedRuleSpan(const ActiveRulePlan &plan, int bucket)
{
	if (!plan.cachedEntry || bucket < 0 || bucket >= kActiveRuleBucketCount) return {};
	const std::size_t count = plan.cachedEntry->bucketCounts[bucket];
	return count == 0
	    ? CachedRuleApplyBucketSpan{}
	    : CachedRuleApplyBucketSpan{plan.cachedEntry->rules + plan.cachedEntry->bucketOffsets[bucket], count};
}

bool activeRulePlanFitsCache(const ActiveRulePlan &plan)
{
	std::size_t total = 0;
	for (const auto &bucket : plan.buckets) total += bucket.size();
	return total <= kActiveRulePlanCacheRuleCapacity;
}

void copyActiveRulePlanSignature(ActiveRulePlanCacheEntry &entry,
                                 const RuleCandidateSignature &signature)
{
	entry.idAtom = signature.idAtom;
	entry.tagId = signature.tagId;
	entry.classCount = signature.classCount;
	entry.root = signature.root;
	for (std::size_t i = 0; i < signature.classCount; ++i)
		entry.classes[i] = signature.classes[i];
}

bool addCachedStyleApplyProperty(CachedStyleApplyOp &op, Property property, int value)
{
	const int propertyIndex = static_cast<int>(property);
	if (propertyIndex < 0 || propertyIndex >= static_cast<int>(Property::Count)) return false;
	if (op.propertyCount >= kCachedStyleApplyOpPropertyCapacity) return false;
	op.properties[op.propertyCount] = static_cast<std::uint8_t>(propertyIndex);
	op.values[op.propertyCount] = value;
	op.propertyCount++;
	return true;
}

std::int32_t cachedLengthValueBits(float value)
{
	std::int32_t bits = 0;
	static_assert(sizeof(bits) == sizeof(value));
	std::memcpy(&bits, &value, sizeof(bits));
	return bits;
}

float cachedLengthValueFromBits(std::int32_t bits)
{
	float value = 0.0f;
	static_assert(sizeof(bits) == sizeof(value));
	std::memcpy(&value, &bits, sizeof(value));
	return value;
}

void storeCachedLengthSpec(CachedStyleApplyOp &op, int valueSlot, const CssLengthSpec &length)
{
	if (valueSlot < 0 || valueSlot + 1 >= static_cast<int>(kCachedStyleApplyOpPropertyCapacity)) return;
	op.values[valueSlot] = cachedLengthValueBits(length.value);
	op.values[valueSlot + 1] = static_cast<std::int32_t>(length.unit);
}

CssLengthSpec loadCachedLengthSpec(const CachedStyleApplyOp &op, int valueSlot)
{
	CssLengthSpec length;
	if (valueSlot < 0 || valueSlot + 1 >= static_cast<int>(kCachedStyleApplyOpPropertyCapacity)) return length;
	length.value = cachedLengthValueFromBits(op.values[valueSlot]);
	length.unit = static_cast<CssLengthUnit>(op.values[valueSlot + 1]);
	return length;
}

bool buildRuntimeLengthApplyOp(CachedStyleApplyOp &op,
                               CachedStyleApplyOpKind kind,
                               CssDeclarationId declaration,
                               const CssLengthSpec &length)
{
	op = CachedStyleApplyOp{};
	op.kind = kind;
	op.declaration = static_cast<std::uint8_t>(declaration);
	storeCachedLengthSpec(op, 0, length);
	return true;
}

bool fixedCachedLengthValue(const CssLengthSpec &length, int &value)
{
	switch (length.unit) {
	case CssLengthUnit::Raw:
		value = rawNumber(length.value);
		return true;
	case CssLengthUnit::Px:
		value = cssPixelLength(length.value);
		return true;
	default:
		return false;
	}
}

bool fixedCachedBorderWidth(const CssLengthSpec &length, int &value)
{
	if (length.unit != CssLengthUnit::Raw && length.unit != CssLengthUnit::Px) return false;
	value = resolveBorderWidth(length, -1);
	return value >= 0;
}

bool percentCachedLengthValue(const CssLengthSpec &length, int &value)
{
	if (length.unit != CssLengthUnit::Percent) return false;
	value = roundToInt(static_cast<double>(length.value) * 10.0);
	return true;
}

bool addCachedUniformBorderWidth(CachedStyleApplyOp &op, int width)
{
	if (!addCachedStyleApplyProperty(op, Property::BorderWidth, width)) return false;
	return true;
}

bool addCachedLengthDeclaration(CachedStyleApplyOp &op, CssDeclarationId declaration, const CssLengthSpec &length)
{
	int value = 0;
	if (isBorderWidthDeclaration(declaration)) {
		if (!fixedCachedBorderWidth(length, value)) return false;
	} else if (!fixedCachedLengthValue(length, value)) return false;
	switch (declaration) {
	case CssDeclarationId::Gap: return addCachedStyleApplyProperty(op, Property::Gap, value);
	case CssDeclarationId::MinWidth: return addCachedStyleApplyProperty(op, Property::MinWidth, value);
	case CssDeclarationId::MinHeight: return addCachedStyleApplyProperty(op, Property::MinHeight, value);
	case CssDeclarationId::MaxWidth: return addCachedStyleApplyProperty(op, Property::MaxWidth, value);
	case CssDeclarationId::MaxHeight: return addCachedStyleApplyProperty(op, Property::MaxHeight, value);
	case CssDeclarationId::PaddingTop: return addCachedStyleApplyProperty(op, Property::PaddingTop, value);
	case CssDeclarationId::PaddingRight: return addCachedStyleApplyProperty(op, Property::PaddingRight, value);
	case CssDeclarationId::PaddingBottom: return addCachedStyleApplyProperty(op, Property::PaddingBottom, value);
	case CssDeclarationId::PaddingLeft: return addCachedStyleApplyProperty(op, Property::PaddingLeft, value);
	case CssDeclarationId::MarginTop: return addCachedStyleApplyProperty(op, Property::MarginTop, value);
	case CssDeclarationId::MarginRight: return addCachedStyleApplyProperty(op, Property::MarginRight, value);
	case CssDeclarationId::MarginBottom: return addCachedStyleApplyProperty(op, Property::MarginBottom, value);
	case CssDeclarationId::MarginLeft: return addCachedStyleApplyProperty(op, Property::MarginLeft, value);
	case CssDeclarationId::BorderWidth: return addCachedUniformBorderWidth(op, value);
	case CssDeclarationId::BorderTopWidth: return addCachedStyleApplyProperty(op, Property::BorderTopWidth, value);
	case CssDeclarationId::BorderRightWidth: return addCachedStyleApplyProperty(op, Property::BorderRightWidth, value);
	case CssDeclarationId::BorderBottomWidth: return addCachedStyleApplyProperty(op, Property::BorderBottomWidth, value);
	case CssDeclarationId::BorderLeftWidth: return addCachedStyleApplyProperty(op, Property::BorderLeftWidth, value);
	case CssDeclarationId::FontSize: return addCachedStyleApplyProperty(op, Property::FontSize, value);
#if GEA_CSS_TRANSFORMS
	case CssDeclarationId::Perspective: return addCachedStyleApplyProperty(op, Property::Perspective, value);
#endif
	case CssDeclarationId::MaskImage:
		return addCachedStyleApplyProperty(op, Property::MaskRightFadeWidth, std::max(0, value));
	default:
		return false;
	}
}

bool addCachedSizeDeclaration(CachedStyleApplyOp &op,
                              CssDeclarationId declaration,
                              const CssLengthSpec &length)
{
	const bool width = declaration == CssDeclarationId::Width;
	const bool height = declaration == CssDeclarationId::Height;
	if (!width && !height) return false;
	int value = 0;
	if (length.unit == CssLengthUnit::Auto) {
		return addCachedStyleApplyProperty(op, width ? Property::Width : Property::Height, kUnset) &&
		       addCachedStyleApplyProperty(op, width ? Property::WidthPercent : Property::HeightPercent, kUnset);
	}
	if (percentCachedLengthValue(length, value))
		return addCachedStyleApplyProperty(op, width ? Property::WidthPercent : Property::HeightPercent, value);
	if (fixedCachedLengthValue(length, value))
		return addCachedStyleApplyProperty(op, width ? Property::Width : Property::Height, value);
	return false;
}

bool addCachedPositionDeclaration(CachedStyleApplyOp &op,
                                  CssDeclarationId declaration,
                                  const CssLengthSpec &length)
{
	Property lengthProperty = Property::Top;
	Property percentProperty = Property::TopPercent;
	switch (declaration) {
	case CssDeclarationId::Top: lengthProperty = Property::Top; percentProperty = Property::TopPercent; break;
	case CssDeclarationId::Right: lengthProperty = Property::Right; percentProperty = Property::RightPercent; break;
	case CssDeclarationId::Bottom: lengthProperty = Property::Bottom; percentProperty = Property::BottomPercent; break;
	case CssDeclarationId::Left: lengthProperty = Property::Left; percentProperty = Property::LeftPercent; break;
	default: return false;
	}
	int value = 0;
	if (percentCachedLengthValue(length, value)) return addCachedStyleApplyProperty(op, percentProperty, value);
	if (fixedCachedLengthValue(length, value)) return addCachedStyleApplyProperty(op, lengthProperty, value);
	return false;
}

bool addCachedBorderRadiusCorner(CachedStyleApplyOp &op, int corner, const CssLengthSpec &length)
{
	int value = 0;
	if (percentCachedLengthValue(length, value))
		return addCachedStyleApplyProperty(op, borderRadiusPercentProperty(corner), value);
	if (fixedCachedLengthValue(length, value))
		return addCachedStyleApplyProperty(op, borderRadiusLengthProperty(corner), value);
	return false;
}

bool addCachedBorderRadiusDeclaration(CachedStyleApplyOp &op,
                                      CssDeclarationId declaration,
                                      const CssCompiledValue &compiled)
{
	if (declaration == CssDeclarationId::BorderRadius) {
		for (int corner = 0; corner < GEA_CSS_RADIUS_COUNT; ++corner)
			if (!addCachedBorderRadiusCorner(op, corner, compiled.lengths[corner])) return false;
		return true;
	}
	if (declaration == CssDeclarationId::BorderTopLeftRadius)
		return addCachedBorderRadiusCorner(op, 0, compiled.lengths[0]);
	if (declaration == CssDeclarationId::BorderTopRightRadius)
		return addCachedBorderRadiusCorner(op, 1, compiled.lengths[0]);
	if (declaration == CssDeclarationId::BorderBottomRightRadius)
		return addCachedBorderRadiusCorner(op, 2, compiled.lengths[0]);
	if (declaration == CssDeclarationId::BorderBottomLeftRadius)
		return addCachedBorderRadiusCorner(op, 3, compiled.lengths[0]);
	return false;
}

bool addCachedBoxDeclaration(CachedStyleApplyOp &op,
                             CssDeclarationId declaration,
                             const CssCompiledValue &compiled)
{
	Property properties[4]{};
	switch (declaration) {
	case CssDeclarationId::Padding:
		properties[0] = Property::PaddingTop;
		properties[1] = Property::PaddingRight;
		properties[2] = Property::PaddingBottom;
		properties[3] = Property::PaddingLeft;
		break;
	case CssDeclarationId::Margin:
		properties[0] = Property::MarginTop;
		properties[1] = Property::MarginRight;
		properties[2] = Property::MarginBottom;
		properties[3] = Property::MarginLeft;
		break;
	case CssDeclarationId::Inset:
		properties[0] = Property::Top;
		properties[1] = Property::Right;
		properties[2] = Property::Bottom;
		properties[3] = Property::Left;
		break;
	default:
		return false;
	}
	int values[4]{};
	for (int i = 0; i < 4; ++i)
		if (!fixedCachedLengthValue(compiled.lengths[i], values[i])) return false;
	for (int i = 0; i < 4; ++i)
		if (!addCachedStyleApplyProperty(op, properties[i], values[i])) return false;
	return true;
}

bool addCachedKeywordDeclaration(CachedStyleApplyOp &op, CssDeclarationId declaration, int value)
{
	switch (declaration) {
	case CssDeclarationId::Display: return addCachedStyleApplyProperty(op, Property::Display, value);
	case CssDeclarationId::ObjectFit: return addCachedStyleApplyProperty(op, Property::ImageFit, value);
	case CssDeclarationId::FlexDirection: return addCachedStyleApplyProperty(op, Property::FlexDirection, value);
	case CssDeclarationId::FlexWrap: return addCachedStyleApplyProperty(op, Property::FlexWrap, value);
	case CssDeclarationId::JustifyContent: return addCachedStyleApplyProperty(op, Property::JustifyContent, value);
	case CssDeclarationId::AlignItems: return addCachedStyleApplyProperty(op, Property::AlignItems, value);
	case CssDeclarationId::JustifyItems: return addCachedStyleApplyProperty(op, Property::JustifyItems, value);
	case CssDeclarationId::AlignContent: return addCachedStyleApplyProperty(op, Property::AlignContent, value);
	case CssDeclarationId::JustifySelf: return addCachedStyleApplyProperty(op, Property::JustifySelf, value);
#if GEA_CSS_GRID
	case CssDeclarationId::GridRowStart: return addCachedStyleApplyProperty(op, Property::GridRowStart, value);
	case CssDeclarationId::GridColumnStart: return addCachedStyleApplyProperty(op, Property::GridColumnStart, value);
	case CssDeclarationId::GridRowEnd: return addCachedStyleApplyProperty(op, Property::GridRowEnd, value);
	case CssDeclarationId::GridColumnEnd: return addCachedStyleApplyProperty(op, Property::GridColumnEnd, value);
#endif
	case CssDeclarationId::AlignSelf: return addCachedStyleApplyProperty(op, Property::AlignSelf, value);
	case CssDeclarationId::Position: return addCachedStyleApplyProperty(op, Property::Position, value);
	case CssDeclarationId::TextAlign: return addCachedStyleApplyProperty(op, Property::TextAlign, value);
	case CssDeclarationId::TextAlignLast: return addCachedStyleApplyProperty(op, Property::TextAlignLast, value);
	case CssDeclarationId::TextWrap:
	case CssDeclarationId::TextWrapStyle: return addCachedStyleApplyProperty(op, Property::TextWrapStyle, value);
	case CssDeclarationId::VerticalAlign: return addCachedStyleApplyProperty(op, Property::VerticalAlign, value);
	case CssDeclarationId::TextDecoration: return addCachedStyleApplyProperty(op, Property::TextDecoration, value);
	case CssDeclarationId::TextTransform: return addCachedStyleApplyProperty(op, Property::TextTransform, value);
	case CssDeclarationId::WhiteSpace: return addCachedStyleApplyProperty(op, Property::WhiteSpace, value);
	case CssDeclarationId::TextOverflow: return addCachedStyleApplyProperty(op, Property::TextOverflow, value);
#if GEA_CSS_TRANSFORMS
	case CssDeclarationId::TransformStyle: return addCachedStyleApplyProperty(op, Property::TransformStyle, value);
#endif
	case CssDeclarationId::Visibility: return addCachedStyleApplyProperty(op, Property::Visibility, value);
	case CssDeclarationId::BackfaceVisibility: return addCachedStyleApplyProperty(op, Property::Backface, value);
	case CssDeclarationId::PointerEvents: return addCachedStyleApplyProperty(op, Property::PointerEvents, value);
	case CssDeclarationId::Overflow: return addCachedStyleApplyProperty(op, Property::Overflow, value);
	case CssDeclarationId::OverflowX: return addCachedStyleApplyProperty(op, Property::OverflowX, value);
	case CssDeclarationId::OverflowY: return addCachedStyleApplyProperty(op, Property::OverflowY, value);
	case CssDeclarationId::FontFamily: return addCachedStyleApplyProperty(op, Property::FontId, value);
	case CssDeclarationId::FontStretch: return addCachedStyleApplyProperty(op, Property::FontStretch, value);
	case CssDeclarationId::FontWeight: return addCachedStyleApplyProperty(op, Property::FontWeight, value);
	default: return false;
	}
}

std::int16_t cachedInt16Value(int value)
{
	return static_cast<std::int16_t>(std::clamp(value, -32768, 32767));
}

bool cachedTransformTranslateValue(const CssLengthSpec &length,
                                   bool allowPercent,
                                   int &px,
                                   int &percent)
{
	px = 0;
	percent = 0;
	if (allowPercent && percentCachedLengthValue(length, percent)) return true;
	return fixedCachedLengthValue(length, px);
}

bool buildCachedTransformApplyOp(const CssCompiledValue &compiled, CachedStyleApplyOp &op)
{
#if GEA_CSS_TRANSFORMS
	if (compiled.kind != CssCompiledKind::Transform) return false;
	TransformComponents transform;
	transform.rotateX = compiled.values[0];
	transform.rotateY = compiled.values[1];
	transform.rotateZ = compiled.values[2];
	transform.scaleX = compiled.values[3];
	transform.scaleY = compiled.values[4];
	transform.scaleZ = compiled.values[5];
	if ((compiled.flags & (1u << 3)) != 0 &&
	    !cachedTransformTranslateValue(compiled.lengths[0], true, transform.translateX, transform.translateXPercent))
		return false;
	if ((compiled.flags & (1u << 4)) != 0 &&
	    !cachedTransformTranslateValue(compiled.lengths[1], true, transform.translateY, transform.translateYPercent))
		return false;
	if ((compiled.flags & (1u << 5)) != 0) {
		int unusedPercent = 0;
		if (!cachedTransformTranslateValue(compiled.lengths[2], false, transform.translateZ, unusedPercent)) return false;
	}

	op = CachedStyleApplyOp{};
	op.kind = CachedStyleApplyOpKind::Transform;
	op.values[0] = compiled.flags != 0;
	op.values[1] = (compiled.flags >> 10) & 7;
	op.transform[0] = cachedInt16Value(transform.rotateX);
	op.transform[1] = cachedInt16Value(transform.rotateY);
	op.transform[2] = cachedInt16Value(transform.rotateZ);
	op.transform[3] = cachedInt16Value(transform.translateX);
	op.transform[4] = cachedInt16Value(transform.translateY);
	op.transform[5] = cachedInt16Value(transform.translateZ);
	op.transform[6] = cachedInt16Value(transform.translateXPercent);
	op.transform[7] = cachedInt16Value(transform.translateYPercent);
	op.transform[8] = cachedInt16Value(transform.scaleX);
	op.transform[9] = cachedInt16Value(transform.scaleY);
	op.transform[10] = cachedInt16Value(transform.scaleZ);
	return true;
#else
	(void)compiled; (void)op; return false;
#endif
}

bool buildCachedCompiledTransformApplyOp(const CssCompiledValue &compiled, CachedStyleApplyOp &op)
{
	if (compiled.kind != CssCompiledKind::Transform) return false;
	op = CachedStyleApplyOp{};
	op.kind = CachedStyleApplyOpKind::CompiledTransform;
	return true;
}

bool buildCachedColorApplyOp(const CssCompiledValue &compiled, CachedStyleApplyOp &op)
{
	if (compiled.kind != CssCompiledKind::Color) return false;
	op = CachedStyleApplyOp{};
	op.kind = CachedStyleApplyOpKind::Color;
	op.declaration = static_cast<std::uint8_t>(compiled.declaration);
	op.values[0] = compiled.values[0];
	op.values[1] = compiled.values[1];
	op.values[2] = compiled.values[2];
	return true;
}

bool buildCachedColorVarApplyOp(const CssCompiledValue &compiled, CachedStyleApplyOp &op)
{
	if (compiled.kind != CssCompiledKind::ColorVar) return false;
	op = CachedStyleApplyOp{};
	op.kind = CachedStyleApplyOpKind::ColorVar;
	op.declaration = static_cast<std::uint8_t>(compiled.declaration);
	op.values[0] = compiled.values[0];
	op.values[1] = compiled.values[1];
	op.values[2] = compiled.values[2];
	op.values[3] = compiled.aux == 0 ? -1 : compiled.values[3];
	return true;
}

bool compiledLinearGradientIsStaticLiteral(const CssCompiledLinearGradient &gradient)
{
	return gradient.fromColorAtom == kInvalidCssAtom &&
	       gradient.midColorAtom == kInvalidCssAtom &&
	       gradient.toColorAtom == kInvalidCssAtom &&
	       gradient.fromColorHasFallback == 0 &&
	       gradient.midColorHasFallback == 0 &&
	       gradient.toColorHasFallback == 0;
}

bool compiledRadialGradientIsStaticLiteral(const CssCompiledRadialGradient &gradient)
{
	return gradient.fromColorAtom == kInvalidCssAtom &&
	       gradient.toColorAtom == kInvalidCssAtom &&
	       gradient.fromColorHasFallback == 0 &&
	       gradient.toColorHasFallback == 0;
}

bool cachedStaticGridLineWidth(const CssLengthSpec &length, std::uint8_t &out)
{
	int px = 0;
	if (!fixedCachedLengthValue(length, px)) return false;
	if (px <= 0) {
		out = 0;
		return true;
	}
	out = static_cast<std::uint8_t>(std::max(1, std::min(px, 255)));
	return true;
}

bool buildCachedStaticBackgroundApplyOp(const CssCompiledValue &compiled, CachedStyleApplyOp &op)
{
	if (compiled.kind != CssCompiledKind::Background) return false;
	const std::uint16_t handle = static_cast<std::uint16_t>(compiled.values[0]);
	const CssCompiledBackground *background = compiledCssBackgroundForHandle(handle);
	if (!background || !background->hasGradient) return false;
	if (!compiledLinearGradientIsStaticLiteral(background->gradient)) return false;
	if (background->hasOverlayGradient &&
	    !compiledLinearGradientIsStaticLiteral(background->overlayGradient))
		return false;
	if (background->hasRadialGradient &&
	    !compiledRadialGradientIsStaticLiteral(background->radialGradient))
		return false;

	std::uint8_t gridAxes = background->gridAxes;
	std::uint8_t gridLineX = 0;
	std::uint8_t gridLineY = 0;
	if (background->hasGridLineX) {
		if (!cachedStaticGridLineWidth(background->gridLineX, gridLineX)) return false;
		if (gridLineX == 0) gridAxes &= static_cast<std::uint8_t>(~1u);
	}
	if (background->hasGridLineY) {
		if (!cachedStaticGridLineWidth(background->gridLineY, gridLineY)) return false;
		if (gridLineY == 0) gridAxes &= static_cast<std::uint8_t>(~2u);
	}

	op = CachedStyleApplyOp{};
	op.kind = CachedStyleApplyOpKind::StaticBackground;
	op.declaration = static_cast<std::uint8_t>(compiled.declaration);
	op.values[0] = handle;
	op.values[1] = gridAxes;
	op.values[2] = gridLineX;
	op.values[3] = gridLineY;
	return true;
}

bool buildCachedBackgroundApplyOp(const CssCompiledValue &compiled, CachedStyleApplyOp &op)
{
	if (compiled.kind != CssCompiledKind::Background) return false;
	if (buildCachedStaticBackgroundApplyOp(compiled, op)) return true;
	const std::uint16_t handle = static_cast<std::uint16_t>(compiled.values[0]);
	if (!compiledCssBackgroundForHandle(handle)) return false;
	op = CachedStyleApplyOp{};
	op.kind = CachedStyleApplyOpKind::Background;
	op.declaration = static_cast<std::uint8_t>(compiled.declaration);
	op.values[0] = handle;
	return true;
}

bool buildCachedGridTemplateApplyOp(const CssCompiledValue &compiled, CachedStyleApplyOp &op)
{
	if (compiled.kind != CssCompiledKind::GridTemplate) return false;
	if (compiled.declaration != CssDeclarationId::GridTemplateColumns &&
	    compiled.declaration != CssDeclarationId::GridTemplateRows)
		return false;
	const std::uint16_t handle = static_cast<std::uint16_t>(compiled.values[0]);
	if (!compiledCssGridTemplateForHandle(handle)) return false;
	op = CachedStyleApplyOp{};
	op.kind = CachedStyleApplyOpKind::GridTemplate;
	op.declaration = static_cast<std::uint8_t>(compiled.declaration);
	op.values[0] = handle;
	return true;
}

bool buildCachedBackgroundSizeApplyOp(const CssCompiledValue &compiled, CachedStyleApplyOp &op)
{
	if (compiled.kind != CssCompiledKind::BackgroundSize) return false;
	int stepX = 0;
	int stepY = 0;
	if (!fixedCachedLengthValue(compiled.lengths[0], stepX) ||
	    !fixedCachedLengthValue(compiled.lengths[1], stepY))
		return false;
	op = CachedStyleApplyOp{};
	op.kind = CachedStyleApplyOpKind::BackgroundSize;
	op.values[0] = std::clamp(stepX, 0, 65535);
	op.values[1] = std::clamp(stepY, 0, 65535);
	return true;
}

bool buildRuntimeBackgroundSizeApplyOp(const CssCompiledValue &compiled, CachedStyleApplyOp &op)
{
	if (compiled.kind != CssCompiledKind::BackgroundSize) return false;
	op = CachedStyleApplyOp{};
	op.kind = CachedStyleApplyOpKind::RuntimeBackgroundSize;
	storeCachedLengthSpec(op, 0, compiled.lengths[0]);
	storeCachedLengthSpec(op, 2, compiled.lengths[1]);
	return true;
}

bool buildCachedStyleApplyOp(const CssCompiledValue *compiled, CachedStyleApplyOp &op)
{
	op = CachedStyleApplyOp{};
	if (!compiled) return false;
	switch (compiled->kind) {
	case CssCompiledKind::Noop:
		op.kind = CachedStyleApplyOpKind::Noop;
		return true;
	case CssCompiledKind::DirectProperty: {
		const int propertyIndex = compiled->values[0];
		if (propertyIndex < 0 || propertyIndex >= static_cast<int>(Property::Count)) return false;
		return addCachedStyleApplyProperty(op, static_cast<Property>(propertyIndex), compiled->values[1]);
	}
	case CssCompiledKind::DirectPropertyGroup: {
		int count = compiled->aux;
		if (count < 0 || count > static_cast<int>(kCachedStyleApplyOpPropertyCapacity)) return false;
		for (int i = 0; i < count; ++i) {
			const int propertyIndex = compiled->values[i * 2];
			if (propertyIndex < 0 || propertyIndex >= static_cast<int>(Property::Count)) return false;
			if (!addCachedStyleApplyProperty(op,
			                                 static_cast<Property>(propertyIndex),
			                                 compiled->values[1 + i * 2])) return false;
		}
		return op.propertyCount != 0;
	}
	case CssCompiledKind::Keyword:
		return addCachedKeywordDeclaration(op, compiled->declaration, compiled->values[0]);
	case CssCompiledKind::Opacity:
		return addCachedStyleApplyProperty(op, Property::Opacity, compiled->values[0]);
	case CssCompiledKind::Number:
		if (compiled->declaration == CssDeclarationId::ZIndex)
			return addCachedStyleApplyProperty(op, Property::ZIndex, compiled->values[0]);
		if (compiled->declaration == CssDeclarationId::FlexGrow)
			return addCachedStyleApplyProperty(op, Property::Flex, compiled->values[0]);
		if (compiled->declaration == CssDeclarationId::FlexShrink)
			return addCachedStyleApplyProperty(op, Property::FlexShrink, compiled->values[0]);
		if (compiled->declaration == CssDeclarationId::FontWeight)
			return addCachedStyleApplyProperty(op, Property::FontWeight, compiled->values[0]);
		return false;
	case CssCompiledKind::Length:
		if (addCachedLengthDeclaration(op, compiled->declaration, compiled->lengths[0])) return true;
		return buildRuntimeLengthApplyOp(op,
		                                 CachedStyleApplyOpKind::RuntimeLength,
		                                 compiled->declaration,
		                                 compiled->lengths[0]);
	case CssCompiledKind::Size:
		if (addCachedSizeDeclaration(op, compiled->declaration, compiled->lengths[0])) return true;
		return buildRuntimeLengthApplyOp(op,
		                                 CachedStyleApplyOpKind::RuntimeSize,
		                                 compiled->declaration,
		                                 compiled->lengths[0]);
	case CssCompiledKind::PositionOffset:
		if (addCachedPositionDeclaration(op, compiled->declaration, compiled->lengths[0])) return true;
		return buildRuntimeLengthApplyOp(op,
		                                 CachedStyleApplyOpKind::RuntimePositionOffset,
		                                 compiled->declaration,
		                                 compiled->lengths[0]);
	case CssCompiledKind::Box:
		if (addCachedBoxDeclaration(op, compiled->declaration, *compiled)) return true;
		op = CachedStyleApplyOp{};
		op.kind = CachedStyleApplyOpKind::CompiledBox;
		return true;
	case CssCompiledKind::Color:
		return buildCachedColorApplyOp(*compiled, op);
	case CssCompiledKind::ColorVar:
		return buildCachedColorVarApplyOp(*compiled, op);
	case CssCompiledKind::Rotate:
		return addCachedStyleApplyProperty(op, Property::RotatePresent, compiled->aux) &&
		       addCachedStyleApplyProperty(op, Property::RotateAngle, compiled->values[0]) &&
		       addCachedStyleApplyProperty(op, Property::RotateAxisX, compiled->values[1]) &&
		       addCachedStyleApplyProperty(op, Property::RotateAxisY, compiled->values[2]) &&
		       addCachedStyleApplyProperty(op, Property::RotateAxisZ, compiled->values[3]);
	case CssCompiledKind::Scale:
		return addCachedStyleApplyProperty(op, Property::ScalePresent, compiled->aux) &&
		       addCachedStyleApplyProperty(op, Property::ScaleX, compiled->values[0]) &&
		       addCachedStyleApplyProperty(op, Property::ScaleY, compiled->values[1]) &&
		       addCachedStyleApplyProperty(op, Property::ScaleZ, compiled->values[2]);
	case CssCompiledKind::OriginPair:
		if (compiled->declaration == CssDeclarationId::TransformOrigin)
			return addCachedStyleApplyProperty(op, Property::TransformOriginX, compiled->values[0]) &&
			       addCachedStyleApplyProperty(op, Property::TransformOriginY, compiled->values[1]);
		if (compiled->declaration == CssDeclarationId::PerspectiveOrigin)
			return addCachedStyleApplyProperty(op, Property::PerspectiveOriginX, compiled->values[0]) &&
			       addCachedStyleApplyProperty(op, Property::PerspectiveOriginY, compiled->values[1]);
		return false;
	case CssCompiledKind::Transform:
		if (compiled->declaration == CssDeclarationId::Translate) { op.kind = CachedStyleApplyOpKind::CompiledTransform; return true; }
		return buildCachedTransformApplyOp(*compiled, op) ||
		       buildCachedCompiledTransformApplyOp(*compiled, op);
	case CssCompiledKind::Background:
		return buildCachedBackgroundApplyOp(*compiled, op);
	case CssCompiledKind::BackgroundSize:
		if (buildCachedBackgroundSizeApplyOp(*compiled, op)) return true;
		return buildRuntimeBackgroundSizeApplyOp(*compiled, op);
#if GEA_CSS_GRID
	case CssCompiledKind::GridTemplate:
		return buildCachedGridTemplateApplyOp(*compiled, op);
#endif
	case CssCompiledKind::LineHeight:
		if (compiled->aux == 0 && addCachedStyleApplyProperty(op, Property::LineHeight, 0)) return true;
		op = CachedStyleApplyOp{};
		op.kind = CachedStyleApplyOpKind::RuntimeLineHeight;
		op.values[0] = compiled->aux;
		storeCachedLengthSpec(op, 1, compiled->lengths[0]);
		return true;
	case CssCompiledKind::FilterBlur: {
		int value = 0;
		if (compiled->aux != 0 && !fixedCachedLengthValue(compiled->lengths[0], value)) {
			op = CachedStyleApplyOp{};
			op.kind = CachedStyleApplyOpKind::RuntimeFilterBlur;
			op.values[0] = compiled->aux;
			storeCachedLengthSpec(op, 1, compiled->lengths[0]);
			return true;
		}
		value = std::clamp(value, 0, 64);
		return addCachedStyleApplyProperty(op, Property::FilterPresent, compiled->aux != 0) &&
		       addCachedStyleApplyProperty(op, Property::FilterBlur, value);
	}
	case CssCompiledKind::Flex: {
		if (!addCachedStyleApplyProperty(op, Property::Flex, compiled->values[0])) return false;
		if (!addCachedStyleApplyProperty(op, Property::FlexShrink, compiled->values[1])) return false;
		if (compiled->aux == 0)
			return addCachedStyleApplyProperty(op, Property::FlexBasis, kUnset);
		int basis = 0;
		if (!fixedCachedLengthValue(compiled->lengths[0], basis)) {
			op = CachedStyleApplyOp{};
			op.kind = CachedStyleApplyOpKind::RuntimeFlex;
			op.values[0] = compiled->values[0];
			op.values[1] = compiled->values[1];
			storeCachedLengthSpec(op, 2, compiled->lengths[0]);
			return true;
		}
		return addCachedStyleApplyProperty(op, Property::FlexBasis, basis);
	}
	case CssCompiledKind::FlexBasis: {
		if (compiled->aux == 0) return addCachedStyleApplyProperty(op, Property::FlexBasis, kUnset);
		int basis = 0;
		if (fixedCachedLengthValue(compiled->lengths[0], basis))
			return addCachedStyleApplyProperty(op, Property::FlexBasis, basis);
		op = CachedStyleApplyOp{};
		op.kind = CachedStyleApplyOpKind::RuntimeFlexBasis;
		storeCachedLengthSpec(op, 0, compiled->lengths[0]);
		return true;
	}
	case CssCompiledKind::BorderShorthand: {
		int width = 0;
		if (!fixedCachedBorderWidth(compiled->lengths[0], width) ||
		    (compiled->aux != 0 && compiled->values[1] != 255)) {
			op = CachedStyleApplyOp{};
			op.kind = CachedStyleApplyOpKind::RuntimeBorderShorthand;
			op.borderRelief = static_cast<uint8_t>(compiled->values[2]);
			storeCachedLengthSpec(op, 0, compiled->lengths[0]);
			op.values[2] = compiled->aux != 0 ? compiled->values[0] : 0;
			op.values[3] = compiled->aux != 0 ? compiled->values[1] : -1;
			return true;
		}
		if (!addCachedUniformBorderWidth(op, width)) return false;
		if (!addCachedStyleApplyProperty(op, Property::BorderRelief, compiled->values[2])) return false;
		return compiled->aux == 0 ? addCachedStyleApplyProperty(op, Property::BorderColorCurrent, 1) : addCachedStyleApplyProperty(op, Property::BorderColor, compiled->values[0]);
	}
	case CssCompiledKind::BorderSideShorthand: {
		const int side = borderSideForDeclaration(compiled->declaration);
		if (side < 0) return false;
		int width = 0;
		if (!fixedCachedBorderWidth(compiled->lengths[0], width) ||
		    (compiled->aux != 0 && compiled->values[1] != 255)) {
			op = CachedStyleApplyOp{};
			op.kind = CachedStyleApplyOpKind::RuntimeBorderSideShorthand;
			op.borderRelief = static_cast<uint8_t>(compiled->values[2]);
			op.declaration = static_cast<std::uint8_t>(compiled->declaration);
			storeCachedLengthSpec(op, 0, compiled->lengths[0]);
			op.values[2] = compiled->aux != 0 ? compiled->values[0] : 0;
			op.values[3] = compiled->aux != 0 ? compiled->values[1] : -1;
			return true;
		}
		if (!addCachedStyleApplyProperty(op, borderSideWidthProperty(side), width)) return false;
		if (!addCachedStyleApplyProperty(op, static_cast<Property>(static_cast<int>(Property::BorderTopRelief) + side), compiled->values[2])) return false;
		return compiled->aux == 0 ? addCachedStyleApplyProperty(op, static_cast<Property>(static_cast<int>(Property::BorderTopColorCurrent) + side), 1) : addCachedStyleApplyProperty(op, borderSideColorProperty(side), compiled->values[0]);
	}
	case CssCompiledKind::BorderRadius:
		if (addCachedBorderRadiusDeclaration(op, compiled->declaration, *compiled)) return true;
		op = CachedStyleApplyOp{};
		op.kind = CachedStyleApplyOpKind::CompiledBorderRadius;
		return true;
	case CssCompiledKind::BoxShadow:
		op = CachedStyleApplyOp{};
		op.kind = CachedStyleApplyOpKind::CompiledBoxShadow;
		return true;
	default:
		return false;
	}
}

bool cachedStyleApplyOpsEqual(const CachedStyleApplyOp &a, const CachedStyleApplyOp &b)
{
	if (a.kind != b.kind) return false;
	if (a.kind == CachedStyleApplyOpKind::Noop)
		return true;
	if (a.kind == CachedStyleApplyOpKind::Transform) {
		if (a.values[0] != b.values[0] || a.values[1] != b.values[1]) return false;
#if GEA_CSS_TRANSFORMS
		for (std::uint8_t i = 0; i < kCachedTransformValueCount; ++i)
			if (a.transform[i] != b.transform[i]) return false;
#endif
		return true;
	}
	if (a.kind == CachedStyleApplyOpKind::CompiledTransform)
		return true;
	if (a.kind == CachedStyleApplyOpKind::RuntimeLength ||
	    a.kind == CachedStyleApplyOpKind::RuntimeSize ||
	    a.kind == CachedStyleApplyOpKind::RuntimePositionOffset)
		return a.declaration == b.declaration &&
		       a.values[0] == b.values[0] &&
		       a.values[1] == b.values[1];
	if (a.kind == CachedStyleApplyOpKind::RuntimeBackgroundSize)
		return a.values[0] == b.values[0] &&
		       a.values[1] == b.values[1] &&
		       a.values[2] == b.values[2] &&
		       a.values[3] == b.values[3];
	if (a.kind == CachedStyleApplyOpKind::RuntimeFlex)
		return a.values[0] == b.values[0] &&
		       a.values[1] == b.values[1] &&
		       a.values[2] == b.values[2] &&
		       a.values[3] == b.values[3];
	if (a.kind == CachedStyleApplyOpKind::RuntimeFlexBasis)
		return a.values[0] == b.values[0] && a.values[1] == b.values[1];
	if (a.kind == CachedStyleApplyOpKind::RuntimeBorderShorthand)
		return a.borderRelief == b.borderRelief && a.values[0] == b.values[0] &&
		       a.values[1] == b.values[1] &&
		       a.values[2] == b.values[2] &&
		       a.values[3] == b.values[3];
	if (a.kind == CachedStyleApplyOpKind::RuntimeBorderSideShorthand)
		return a.borderRelief == b.borderRelief && a.declaration == b.declaration &&
		       a.values[0] == b.values[0] &&
		       a.values[1] == b.values[1] &&
		       a.values[2] == b.values[2] &&
		       a.values[3] == b.values[3];
	if (a.kind == CachedStyleApplyOpKind::RuntimeFilterBlur ||
	    a.kind == CachedStyleApplyOpKind::RuntimeLineHeight)
		return a.values[0] == b.values[0] &&
		       a.values[1] == b.values[1] &&
		       a.values[2] == b.values[2];
	if (a.kind == CachedStyleApplyOpKind::CompiledLength ||
	    a.kind == CachedStyleApplyOpKind::CompiledSize ||
	    a.kind == CachedStyleApplyOpKind::CompiledPositionOffset ||
	    a.kind == CachedStyleApplyOpKind::CompiledBox ||
	    a.kind == CachedStyleApplyOpKind::CompiledBackgroundSize ||
	    a.kind == CachedStyleApplyOpKind::CompiledFlex ||
	    a.kind == CachedStyleApplyOpKind::CompiledFlexBasis ||
	    a.kind == CachedStyleApplyOpKind::CompiledBorderShorthand ||
	    a.kind == CachedStyleApplyOpKind::CompiledBorderSideShorthand ||
	    a.kind == CachedStyleApplyOpKind::CompiledBorderRadius ||
	    a.kind == CachedStyleApplyOpKind::CompiledFilterBlur ||
	    a.kind == CachedStyleApplyOpKind::CompiledBoxShadow ||
	    a.kind == CachedStyleApplyOpKind::CompiledLineHeight)
		return true;
	if (a.kind == CachedStyleApplyOpKind::Color) {
		return a.declaration == b.declaration &&
		       a.values[0] == b.values[0] &&
		       a.values[1] == b.values[1] &&
		       a.values[2] == b.values[2];
	}
	if (a.kind == CachedStyleApplyOpKind::ColorVar) {
		return a.declaration == b.declaration &&
		       a.values[0] == b.values[0] &&
		       a.values[1] == b.values[1] &&
		       a.values[2] == b.values[2] &&
		       a.values[3] == b.values[3];
	}
	if (a.kind == CachedStyleApplyOpKind::Background)
		return a.declaration == b.declaration && a.values[0] == b.values[0];
	if (a.kind == CachedStyleApplyOpKind::StaticBackground)
		return a.declaration == b.declaration && a.values[0] == b.values[0] &&
		       a.values[1] == b.values[1] &&
		       a.values[2] == b.values[2] &&
		       a.values[3] == b.values[3];
	if (a.kind == CachedStyleApplyOpKind::BackgroundSize)
		return a.values[0] == b.values[0] && a.values[1] == b.values[1];
	if (a.kind == CachedStyleApplyOpKind::GridTemplate)
		return a.declaration == b.declaration && a.values[0] == b.values[0];
	if (a.propertyCount != b.propertyCount) return false;
	for (std::uint8_t i = 0; i < a.propertyCount; ++i)
		if (a.properties[i] != b.properties[i] || a.values[i] != b.values[i]) return false;
	return true;
}

std::uint16_t cachedStyleApplyOpForCompiledValue(const CssCompiledValue *compiled)
{
	CachedStyleApplyOp op;
	if (!buildCachedStyleApplyOp(compiled, op)) return kNoCachedStyleApplyOp;
	auto &ops = cachedStyleApplyOps();
	for (std::size_t i = 0; i < ops.size(); ++i)
		if (cachedStyleApplyOpsEqual(ops[i], op)) return static_cast<std::uint16_t>(i);
	if (ops.size() >= kNoCachedStyleApplyOp) return kNoCachedStyleApplyOp;
	ops.push_back(op);
	return static_cast<std::uint16_t>(ops.size() - 1);
}

// The plan's buckets as a cache entry; false when they do not fit.
bool flattenActiveRulePlan(const ActiveRulePlan &plan, ActiveRulePlanCacheEntry &entry)
{
	if (!activeRulePlanFitsCache(plan)) return false;
	const auto &ruleList = rules();
	std::size_t write = 0;
	for (int bucket = 0; bucket < kActiveRuleBucketCount; ++bucket) {
		const auto &src = plan.buckets[bucket];
		const std::size_t count = src.size();
		entry.bucketCounts[bucket] = static_cast<std::uint8_t>(count);
		entry.bucketOffsets[bucket] = static_cast<std::uint8_t>(write);
		for (std::size_t i = 0; i < count; ++i) {
			if (write >= kActiveRulePlanCacheRuleCapacity) return false;
			const int ri = src.at(i);
			if (ri < 0 || static_cast<std::size_t>(ri) >= ruleList.size()) {
				entry.rules[write++] = {};
				continue;
			}
			const CssRule &rule = ruleList[static_cast<std::size_t>(ri)];
			CachedRuleApply &cachedRule = entry.rules[write++];
			if (ri >= static_cast<int>(kNoCachedRuleIndex)) {
				cachedRule = {};
				continue;
			}
			cachedRule.ruleIndex = static_cast<std::uint16_t>(ri);
			cachedRule.compiledValue = rule.compiledValue;
			cachedRule.styleOp =
			    static_cast<std::size_t>(ri) < g_ruleIndex.styleOps.size()
			        ? g_ruleIndex.styleOps[static_cast<std::size_t>(ri)]
			        : cachedStyleApplyOpForCompiledValue(compiledCssValueForHandle(rule.compiledValue));
		}
	}
	return true;
}

void storeActiveRulePlanForSignature(const RuleCandidateSignature &signature, const ActiveRulePlan &plan)
{
	if (!activeRulePlanFitsCache(plan)) return;
	auto &cache = activeRulePlanCache();
	if (cache.size() >= ActiveRulePlanCacheStore::kCapacityLimit) return;
	ActiveRulePlanCacheEntry *slot = cache.tryEmplaceBack();
	if (!slot) return;
	ActiveRulePlanCacheEntry &entry = *slot;
	activeRulePlanCacheLastHit() = cache.size() - 1;
	copyActiveRulePlanSignature(entry, signature);
	if (!flattenActiveRulePlan(plan, entry)) cache.pop_back();
}

bool captureRuleCandidateSignature(int selectorNode, RuleCandidateSignature &signature);

// Plans shared along one top-down subtree recompute. Nodes whose signature
// and whose ancestors' signatures, pair by pair, are the same (one chain
// class) get the same rules from chain-local selectors (kRuleChainLocal), so
// a list of identical rows builds its row, label and icon plans once.
class SharedRulePlans {
public:
	void clear()
	{
		classCount_ = 0;
		for (std::int16_t &key : planKey_) key = 0;
		nextPlan_ = 0;
		inUse_ = -1;
	}
	// The class of a node with `signature` whose parent has `parentClass`
	// (kAboveRoot for the tree root); -1 when the parent has none or the
	// table is full.
	static constexpr int kAboveRoot = -2;
	int chainClass(int parentClass, const RuleCandidateSignature &signature)
	{
		if (parentClass == -1) return -1;
		for (int i = 0; i < classCount_; ++i)
			if (classes_[i].parent == parentClass && classes_[i].same(signature)) return i;
		if (classCount_ == kMaxClasses) return -1;
		ChainClass &added = classes_[classCount_];
		added.parent = static_cast<std::int16_t>(parentClass);
		added.idAtom = signature.idAtom;
		added.tagId = signature.tagId;
		added.classCount = signature.classCount;
		added.root = signature.root;
		for (std::size_t i = 0; i < signature.classCount; ++i) added.classes[i] = signature.classes[i];
		return classCount_++;
	}
	const ActiveRulePlanCacheEntry *find(int chainClass)
	{
		for (int i = 0; i < kMaxPlans; ++i) {
			if (planKey_[i] != chainClass + 1) continue;
			inUse_ = i;
			return &plans_[i];
		}
		return nullptr;
	}
	// Never overwrites the entry find() last handed out.
	void store(int chainClass, const ActiveRulePlan &plan)
	{
		int slot = nextPlan_;
		if (slot == inUse_) slot = (slot + 1) % kMaxPlans;
		nextPlan_ = (slot + 1) % kMaxPlans;
		planKey_[slot] = 0;
		if (flattenActiveRulePlan(plan, plans_[slot])) planKey_[slot] = static_cast<std::int16_t>(chainClass + 1);
	}

private:
	static constexpr int kMaxClasses = 64;
	static constexpr int kMaxPlans = 4;
	// A parent class and a signature; plain fields, so the table is zero-initialized.
	struct ChainClass {
		std::int16_t parent;
		CssAtomId classes[kRuleCandidateCacheClassCapacity];
		CssAtomId idAtom;
		int16_t tagId;
		std::uint8_t classCount;
		bool root;

		bool same(const RuleCandidateSignature &signature) const
		{
			if (idAtom != signature.idAtom || tagId != signature.tagId || classCount != signature.classCount || root != signature.root)
				return false;
			for (std::size_t i = 0; i < classCount; ++i)
				if (classes[i] != signature.classes[i]) return false;
			return true;
		}
	};
	ChainClass classes_[kMaxClasses];
	ActiveRulePlanCacheEntry plans_[kMaxPlans];
	std::int16_t planKey_[kMaxPlans] = {};  // chain class + 1, 0 empty
	int classCount_ = 0;
	int nextPlan_ = 0;
	int inUse_ = -1;
};

SharedRulePlans g_sharedPlans;
// recomputeNodeClassStyles calls in progress. Only the outermost shares
// plans: a nested one could overwrite the entry the outer one is applying.
int g_classRecomputeDepth = 0;

int AncestorKeyFilter::ancestorChainClass(int node) const
{
	RuleCandidateSignature signature;
	if (!captureRuleCandidateSignature(node, signature)) return -1;
	const int parent = treeState().nodes[node].parent;
	return g_sharedPlans.chainClass(parent < 0 ? SharedRulePlans::kAboveRoot : topClass(), signature);
}

bool selectorRuleIsSignatureLocal(const CssRule &rule)
{
	if (rule.selectorType != CssRule::SelectorType::Selector) return true;
	const SelectorPlan *plan = selectorPlanForHandle(rule.selectorPlan);
	if (!plan || !plan->valid || plan->parts.size() != 1) return false;
	const ParsedSimpleSelector &simple = plan->parts.at(0).simple;
	return !simple.wantsFirstChild && !simple.wantsLastChild && !simple.wantsHover;
}

bool signatureContainsClass(const RuleCandidateSignature &signature, CssAtomId classId)
{
	if (classId == kInvalidCssAtom) return false;
	for (std::size_t i = 0; i < signature.classCount; ++i)
		if (signature.classes[i] == classId) return true;
	return false;
}

bool simpleSelectorMatchesSignature(const ParsedSimpleSelector &simple,
                                    const RuleCandidateSignature &signature)
{
	if (!simple.valid || simple.wantsFirstChild || simple.wantsLastChild || simple.wantsHover) return false;
	if (simple.wantsRoot && !signature.root) return false;
	if (simple.hasTag) {
		if (simple.rootTag) {
			if (!signature.root) return false;
		} else if (signature.tagId != simple.tagId) {
			return false;
		}
	}
	if (simple.idAtom != kInvalidCssAtom && signature.idAtom != simple.idAtom) return false;
	for (std::size_t i = 0, n = simple.classIds.size(); i < n; ++i)
		if (!signatureContainsClass(signature, simple.classIds.at(i))) return false;
	return simple.hasMatcher;
}

bool selectorRuleMatchesSignature(const CssRule &rule, const RuleCandidateSignature &signature)
{
	if (rule.selectorType != CssRule::SelectorType::Selector) return true;
	const SelectorPlan *plan = selectorPlanForHandle(rule.selectorPlan);
	if (!plan || !plan->valid || plan->parts.size() != 1) return false;
	return simpleSelectorMatchesSignature(plan->parts.at(0).simple, signature);
}

bool candidateRulesAreSignatureLocal(const RuleCandidateList &candidates,
                                     const std::vector<CssRule> &ruleList)
{
	for (std::size_t i = 0, n = candidates.size(); i < n; ++i) {
		const int ri = candidates[i];
		if (ri < 0 || static_cast<std::size_t>(ri) >= ruleList.size()) return false;
		if (!selectorRuleIsSignatureLocal(ruleList[static_cast<std::size_t>(ri)])) return false;
	}
	return true;
}

bool cascadeRuleBefore(int a, int b)
{
	const std::vector<int> &spec = g_ruleIndex.specificity;
	if (a < 0 || b < 0 ||
	    static_cast<std::size_t>(a) >= spec.size() ||
	    static_cast<std::size_t>(b) >= spec.size())
		return a < b;
	if (rules()[a].userAgent != rules()[b].userAgent) return rules()[a].userAgent;
	return spec[static_cast<std::size_t>(a)] != spec[static_cast<std::size_t>(b)]
	    ? spec[static_cast<std::size_t>(a)] < spec[static_cast<std::size_t>(b)]
	    : a < b;
}

void sortActiveRuleBucketByCascade(ActiveRulePlan::Bucket &bucket)
{
	for (std::size_t i = 1, n = bucket.size(); i < n; ++i) {
		const int rule = bucket.at(i);
		std::size_t j = i;
		while (j > 0 && cascadeRuleBefore(rule, bucket.at(j - 1))) {
			bucket.set(j, bucket.at(j - 1));
			--j;
		}
		bucket.set(j, rule);
	}
}

void sortActiveRulePlanByCascade(ActiveRulePlan &plan)
{
	for (auto &bucket : plan.buckets)
		sortActiveRuleBucketByCascade(bucket);
}

void compactActiveRuleBucket(ActiveRulePlan::Bucket &bucket, const std::uint8_t *skip)
{
	std::size_t write = 0;
	const std::size_t bucketSize = bucket.size();
	for (std::size_t read = 0; read < bucketSize; ++read) {
		if (skip[read]) continue;
		if (write != read) bucket.set(write, bucket.at(read));
		++write;
	}
	if (bucket.spilled)
		bucket.spillCount = write;
	else
		bucket.count = static_cast<std::uint8_t>(write);
}

void addPropertyWrite(PropertyWriteMask &mask, Property property)
{
	if (property == Property::BackgroundColor) { mask.add(Property::BackgroundColor); mask.add(Property::BackgroundAlpha); return; }
	if (property == Property::Color) { mask.add(Property::Color); mask.add(Property::ColorAlpha); return; }
	if (property == Property::BorderColor || property == Property::BorderColorCurrent) {
		for (Property color : {Property::BorderColor, Property::BorderColorCurrent,
		     Property::BorderTopColor, Property::BorderRightColor, Property::BorderBottomColor, Property::BorderLeftColor,
		     Property::BorderTopColorCurrent, Property::BorderRightColorCurrent, Property::BorderBottomColorCurrent, Property::BorderLeftColorCurrent, Property::BorderAlpha, Property::BorderTopAlpha, Property::BorderRightAlpha, Property::BorderBottomAlpha, Property::BorderLeftAlpha}) mask.add(color);
		return;
	}
	for (int side = 0; side < 4; ++side) {
		const Property current = static_cast<Property>(static_cast<int>(Property::BorderTopColorCurrent) + side);
		if (property == borderSideColorProperty(side) || property == current) { mask.add(current); mask.add(borderSideColorProperty(side)); mask.add(static_cast<Property>(static_cast<int>(Property::BorderTopAlpha) + side)); return; }
	}
	switch (property) {
	case Property::BorderRelief:
		for (int side = 0; side < 4; ++side) mask.add(static_cast<Property>(static_cast<int>(Property::BorderTopRelief) + side));
		return;
	case Property::BorderWidth:
		mask.add(property);
		for (int side = 0; side < 4; ++side) mask.add(borderSideWidthProperty(side));
		return;

	case Property::PaddingLeft:
	case Property::PaddingLeftExpression: mask.add(Property::PaddingLeft); mask.add(Property::PaddingLeftExpression); return;
	case Property::PaddingBottom:
	case Property::PaddingBottomExpression: mask.add(Property::PaddingBottom); mask.add(Property::PaddingBottomExpression); return;
	case Property::PaddingRight:
	case Property::PaddingRightExpression: mask.add(Property::PaddingRight); mask.add(Property::PaddingRightExpression); return;
	case Property::PaddingTop:
	case Property::PaddingTopExpression: mask.add(Property::PaddingTop); mask.add(Property::PaddingTopExpression); return;
	case Property::Gap:
		mask.add(property); mask.add(Property::RowGap); mask.add(Property::ColumnGap);
		mask.add(Property::RowGapPercent); mask.add(Property::ColumnGapPercent); return;
	case Property::MarginTop:
	case Property::MarginTopExpression: mask.add(Property::MarginTop); mask.add(Property::MarginTopExpression); mask.add(Property::MarginTopAuto); return;
	case Property::MarginRight:
	case Property::MarginRightExpression: mask.add(Property::MarginRight); mask.add(Property::MarginRightExpression); mask.add(Property::MarginRightAuto); return;
	case Property::MarginBottom:
	case Property::MarginBottomExpression: mask.add(Property::MarginBottom); mask.add(Property::MarginBottomExpression); mask.add(Property::MarginBottomAuto); return;
	case Property::MarginLeft:
	case Property::MarginLeftExpression: mask.add(Property::MarginLeft); mask.add(Property::MarginLeftExpression); mask.add(Property::MarginLeftAuto); return;
	case Property::LineHeight:
	case Property::LineHeightExpression:
	case Property::LineHeightMultiplier:
		mask.add(Property::LineHeight); mask.add(Property::LineHeightExpression); mask.add(Property::LineHeightMultiplier); return;
	case Property::FlexBasis:
	case Property::FlexBasisExpression:
		mask.add(Property::FlexBasis); mask.add(Property::FlexBasisExpression); return;
	case Property::WidthExpression:
	case Property::Width:
	case Property::WidthPercent:
		mask.add(Property::WidthExpression);
		mask.add(Property::Width);
		mask.add(Property::WidthPercent);
		return;
	case Property::HeightExpression:
	case Property::Height:
	case Property::HeightPercent:
		mask.add(Property::HeightExpression);
		mask.add(Property::Height);
		mask.add(Property::HeightPercent);
		return;
	case Property::Top:
	case Property::TopPercent:
		mask.add(Property::Top);
		mask.add(Property::TopPercent);
		return;
	case Property::Right:
	case Property::RightPercent:
		mask.add(Property::Right);
		mask.add(Property::RightPercent);
		return;
	case Property::Bottom:
	case Property::BottomPercent:
		mask.add(Property::Bottom);
		mask.add(Property::BottomPercent);
		return;
	case Property::Left:
	case Property::LeftPercent:
		mask.add(Property::Left);
		mask.add(Property::LeftPercent);
		return;
	case Property::BorderRadiusTopLeft:
	case Property::BorderRadiusTopLeftPercent:
		mask.add(Property::BorderRadiusTopLeft);
		mask.add(Property::BorderRadiusTopLeftPercent);
		return;
	case Property::BorderRadiusTopRight:
	case Property::BorderRadiusTopRightPercent:
		mask.add(Property::BorderRadiusTopRight);
		mask.add(Property::BorderRadiusTopRightPercent);
		return;
	case Property::BorderRadiusBottomRight:
	case Property::BorderRadiusBottomRightPercent:
		mask.add(Property::BorderRadiusBottomRight);
		mask.add(Property::BorderRadiusBottomRightPercent);
		return;
	case Property::BorderRadiusBottomLeft:
	case Property::BorderRadiusBottomLeftPercent:
		mask.add(Property::BorderRadiusBottomLeft);
		mask.add(Property::BorderRadiusBottomLeftPercent);
		return;
	case Property::Overflow:
		mask.add(Property::Overflow);
		mask.add(Property::OverflowX);
		mask.add(Property::OverflowY);
		return;
	case Property::OverflowX:
		mask.add(Property::Overflow);
		mask.add(Property::OverflowX);
		return;
	case Property::OverflowY:
		mask.add(Property::Overflow);
		mask.add(Property::OverflowY);
		return;
	default:
		mask.add(property);
		return;
	}
}

void addTransformPropertyWrites(PropertyWriteMask &mask)
{
	mask.add(Property::TransformPresent);
	mask.add(Property::TransformTranslateOuterAxes);
	mask.add(Property::TransformRotate);
	mask.add(Property::TransformRotateX);
	mask.add(Property::TransformRotateY);
	mask.add(Property::TransformTranslateX);
	mask.add(Property::TransformTranslateY);
	mask.add(Property::TransformTranslateZ);
	mask.add(Property::TransformTranslateXPercent);
	mask.add(Property::TransformTranslateYPercent);
	mask.add(Property::TransformScaleX);
	mask.add(Property::TransformScaleY);
	mask.add(Property::TransformScaleZ);
}

void addBoxShadowPropertyWrites(PropertyWriteMask &mask)
{
	mask.add(Property::BoxShadowInset);
	mask.add(Property::BoxShadowOffsetX);
	mask.add(Property::BoxShadowOffsetY);
	mask.add(Property::BoxShadowBlur);
	mask.add(Property::BoxShadowSpread);
	mask.add(Property::BoxShadowColor);
	mask.add(Property::BoxShadowAlpha);
}

bool addColorDeclarationWrites(CssDeclarationId declaration, PropertyWriteMask &mask)
{
	switch (declaration) {
	case CssDeclarationId::Color:
		addPropertyWrite(mask, Property::Color);
		return true;
	case CssDeclarationId::ActiveBackgroundColor:
		mask.add(Property::ActiveBackgroundColor);
		mask.add(Property::HasActiveBackground);
		return true;
	case CssDeclarationId::Background:
		mask.add(Property::BackgroundImage);
		mask.add(Property::BackgroundClip);
		mask.add(Property::BackgroundSizeList);
		mask.add(Property::BackgroundPositionList);
		mask.add(Property::BackgroundRepeatList);
		mask.add(Property::BackgroundAttachmentList);
		mask.add(Property::BackgroundOriginList);
		[[fallthrough]];
	case CssDeclarationId::BackgroundColor:
		mask.add(Property::BackgroundAlpha);
		mask.add(Property::BackgroundColor);
		mask.add(Property::HasBackground);
		return true;
	case CssDeclarationId::BorderColor:
		addPropertyWrite(mask, Property::BorderColor);
		return true;
	case CssDeclarationId::BorderTopColor:
	case CssDeclarationId::BorderRightColor:
	case CssDeclarationId::BorderBottomColor:
	case CssDeclarationId::BorderLeftColor: {
		const int side = declaration == CssDeclarationId::BorderTopColor ? 0 :
		    declaration == CssDeclarationId::BorderRightColor ? 1 :
		    declaration == CssDeclarationId::BorderBottomColor ? 2 : 3;
		addPropertyWrite(mask, borderSideColorProperty(side));
		return true;
	}
	default:
		return false;
	}
}

bool addCompiledValueWrites(const CssCompiledValue &compiled, PropertyWriteMask &mask)
{
	switch (compiled.kind) {
#if !GEA_CSS_GRID
	case CssCompiledKind::GridTemplate: return false;
#endif
	case CssCompiledKind::Noop:
		return true;
	case CssCompiledKind::DirectProperty: {
		const int propertyIndex = compiled.values[0];
		if (propertyIndex < 0 || propertyIndex >= static_cast<int>(Property::Count)) return false;
		addPropertyWrite(mask, static_cast<Property>(propertyIndex));
		return true;
	}
	case CssCompiledKind::DirectPropertyGroup: {
		int count = compiled.aux;
		if (count < 0) count = 0;
		if (count > kDirectPropertyGroupCapacity) count = kDirectPropertyGroupCapacity;
		for (int i = 0; i < count; ++i) {
			const int propertyIndex = compiled.values[i * 2];
			if (propertyIndex < 0 || propertyIndex >= static_cast<int>(Property::Count)) return false;
			addPropertyWrite(mask, static_cast<Property>(propertyIndex));
		}
		return true;
	}
	case CssCompiledKind::Keyword:
		switch (compiled.declaration) {
		case CssDeclarationId::Display: addPropertyWrite(mask, Property::Display); return true;
		case CssDeclarationId::ObjectFit: addPropertyWrite(mask, Property::ImageFit); return true;
		case CssDeclarationId::FlexDirection: addPropertyWrite(mask, Property::FlexDirection); return true;
		case CssDeclarationId::FlexWrap: addPropertyWrite(mask, Property::FlexWrap); return true;
		case CssDeclarationId::JustifyContent: addPropertyWrite(mask, Property::JustifyContent); return true;
		case CssDeclarationId::AlignItems: addPropertyWrite(mask, Property::AlignItems); return true;
		case CssDeclarationId::JustifyItems: addPropertyWrite(mask, Property::JustifyItems); return true;
		case CssDeclarationId::AlignContent: addPropertyWrite(mask, Property::AlignContent); return true;
		case CssDeclarationId::JustifySelf: addPropertyWrite(mask, Property::JustifySelf); return true;
#if GEA_CSS_GRID
		case CssDeclarationId::GridRowStart: addPropertyWrite(mask, Property::GridRowStart); return true;
		case CssDeclarationId::GridColumnStart: addPropertyWrite(mask, Property::GridColumnStart); return true;
		case CssDeclarationId::GridRowEnd: addPropertyWrite(mask, Property::GridRowEnd); return true;
		case CssDeclarationId::GridColumnEnd: addPropertyWrite(mask, Property::GridColumnEnd); return true;
#endif
		case CssDeclarationId::AlignSelf: addPropertyWrite(mask, Property::AlignSelf); return true;
		case CssDeclarationId::Position: addPropertyWrite(mask, Property::Position); return true;
		case CssDeclarationId::TextAlign: addPropertyWrite(mask, Property::TextAlign); return true;
		case CssDeclarationId::TextAlignLast: addPropertyWrite(mask, Property::TextAlignLast); return true;
		case CssDeclarationId::TextWrap:
		case CssDeclarationId::TextWrapStyle: addPropertyWrite(mask, Property::TextWrapStyle); return true;
		case CssDeclarationId::VerticalAlign: addPropertyWrite(mask, Property::VerticalAlign); return true;
		case CssDeclarationId::TextDecoration: addPropertyWrite(mask, Property::TextDecoration); return true;
		case CssDeclarationId::TextTransform: addPropertyWrite(mask, Property::TextTransform); return true;
		case CssDeclarationId::WhiteSpace: addPropertyWrite(mask, Property::WhiteSpace); return true;
		case CssDeclarationId::TextOverflow: addPropertyWrite(mask, Property::TextOverflow); return true;
#if GEA_CSS_TRANSFORMS
		case CssDeclarationId::TransformStyle: addPropertyWrite(mask, Property::TransformStyle); return true;
#endif
		case CssDeclarationId::Visibility: addPropertyWrite(mask, Property::Visibility); return true;
		case CssDeclarationId::BackfaceVisibility: addPropertyWrite(mask, Property::Backface); return true;
		case CssDeclarationId::PointerEvents: addPropertyWrite(mask, Property::PointerEvents); return true;
		case CssDeclarationId::Overflow: addPropertyWrite(mask, Property::Overflow); return true;
		case CssDeclarationId::OverflowX: addPropertyWrite(mask, Property::OverflowX); return true;
		case CssDeclarationId::OverflowY: addPropertyWrite(mask, Property::OverflowY); return true;
		case CssDeclarationId::FontFamily: addPropertyWrite(mask, Property::FontId); return true;
		case CssDeclarationId::FontStretch: addPropertyWrite(mask, Property::FontStretch); return true;
		case CssDeclarationId::FontWeight: addPropertyWrite(mask, Property::FontWeight); return true;
		default: return false;
		}
	case CssCompiledKind::Opacity:
		addPropertyWrite(mask, Property::Opacity);
		return true;
	case CssCompiledKind::Number:
		if (compiled.declaration == CssDeclarationId::ZIndex) {
			addPropertyWrite(mask, Property::ZIndex);
			return true;
		}
		if (compiled.declaration == CssDeclarationId::FlexGrow) {
			addPropertyWrite(mask, Property::Flex);
			return true;
		}
		if (compiled.declaration == CssDeclarationId::FlexShrink) {
			addPropertyWrite(mask, Property::FlexShrink);
			return true;
		}
		if (compiled.declaration == CssDeclarationId::FontWeight) {
			addPropertyWrite(mask, Property::FontWeight);
			return true;
		}
		return false;
	case CssCompiledKind::Flex:
		addPropertyWrite(mask, Property::Flex);
		addPropertyWrite(mask, Property::FlexShrink);
		addPropertyWrite(mask, Property::FlexBasis);
		return true;
	case CssCompiledKind::FlexBasis:
		addPropertyWrite(mask, Property::FlexBasis);
		return true;
	case CssCompiledKind::Length:
		switch (compiled.declaration) {
		case CssDeclarationId::Gap: addPropertyWrite(mask, Property::Gap); return true;
		case CssDeclarationId::MinWidth: addPropertyWrite(mask, Property::MinWidth); return true;
		case CssDeclarationId::MinHeight: addPropertyWrite(mask, Property::MinHeight); return true;
		case CssDeclarationId::MaxWidth: addPropertyWrite(mask, Property::MaxWidth); return true;
		case CssDeclarationId::MaxHeight: addPropertyWrite(mask, Property::MaxHeight); return true;
		case CssDeclarationId::PaddingTop: addPropertyWrite(mask, Property::PaddingTop); return true;
		case CssDeclarationId::PaddingRight: addPropertyWrite(mask, Property::PaddingRight); return true;
		case CssDeclarationId::PaddingBottom: addPropertyWrite(mask, Property::PaddingBottom); return true;
		case CssDeclarationId::PaddingLeft: addPropertyWrite(mask, Property::PaddingLeft); return true;
		case CssDeclarationId::MarginTop: addPropertyWrite(mask, Property::MarginTop); return true;
		case CssDeclarationId::MarginRight: addPropertyWrite(mask, Property::MarginRight); return true;
		case CssDeclarationId::MarginBottom: addPropertyWrite(mask, Property::MarginBottom); return true;
		case CssDeclarationId::MarginLeft: addPropertyWrite(mask, Property::MarginLeft); return true;
		case CssDeclarationId::BorderWidth:
			addPropertyWrite(mask, Property::BorderWidth);
			for (int side = 0; side < 4; ++side) addPropertyWrite(mask, borderSideWidthProperty(side));
			return true;
		case CssDeclarationId::BorderTopWidth: addPropertyWrite(mask, Property::BorderTopWidth); return true;
		case CssDeclarationId::BorderRightWidth: addPropertyWrite(mask, Property::BorderRightWidth); return true;
		case CssDeclarationId::BorderBottomWidth: addPropertyWrite(mask, Property::BorderBottomWidth); return true;
		case CssDeclarationId::BorderLeftWidth: addPropertyWrite(mask, Property::BorderLeftWidth); return true;
		case CssDeclarationId::FontSize: addPropertyWrite(mask, Property::FontSize); return true;
#if GEA_CSS_TRANSFORMS
		case CssDeclarationId::Perspective: addPropertyWrite(mask, Property::Perspective); return true;
#endif
		case CssDeclarationId::MaskImage: addPropertyWrite(mask, Property::MaskRightFadeWidth); return true;
		default: return false;
		}
	case CssCompiledKind::Size:
		if (compiled.declaration == CssDeclarationId::Width) {
			addPropertyWrite(mask, Property::Width);
			return true;
		}
		if (compiled.declaration == CssDeclarationId::Height) {
			addPropertyWrite(mask, Property::Height);
			return true;
		}
		return false;
	case CssCompiledKind::PositionOffset:
		if (compiled.declaration == CssDeclarationId::Top) {
			addPropertyWrite(mask, Property::Top);
			return true;
		}
		if (compiled.declaration == CssDeclarationId::Right) {
			addPropertyWrite(mask, Property::Right);
			return true;
		}
		if (compiled.declaration == CssDeclarationId::Bottom) {
			addPropertyWrite(mask, Property::Bottom);
			return true;
		}
		if (compiled.declaration == CssDeclarationId::Left) {
			addPropertyWrite(mask, Property::Left);
			return true;
		}
		return false;
	case CssCompiledKind::Box:
		if (compiled.declaration == CssDeclarationId::BorderWidth) {
			addPropertyWrite(mask, Property::BorderWidth);
			for (int side = 0; side < 4; ++side) addPropertyWrite(mask, borderSideWidthProperty(side));
			return true;
		}
		if (compiled.declaration == CssDeclarationId::Padding) {
			addPropertyWrite(mask, Property::PaddingTop);
			addPropertyWrite(mask, Property::PaddingRight);
			addPropertyWrite(mask, Property::PaddingBottom);
			addPropertyWrite(mask, Property::PaddingLeft);
			return true;
		}
		if (compiled.declaration == CssDeclarationId::Margin) {
			addPropertyWrite(mask, Property::MarginTop);
			addPropertyWrite(mask, Property::MarginRight);
			addPropertyWrite(mask, Property::MarginBottom);
			addPropertyWrite(mask, Property::MarginLeft);
			return true;
		}
		if (compiled.declaration == CssDeclarationId::Inset) {
			mask.add(Property::Top);
			mask.add(Property::Right);
			mask.add(Property::Bottom);
			mask.add(Property::Left);
			return true;
		}
		return false;
	case CssCompiledKind::Color:
		return addColorDeclarationWrites(compiled.declaration, mask);
	case CssCompiledKind::ColorVar:
		return false;
	case CssCompiledKind::Rotate:
		for (Property p : {Property::RotatePresent, Property::RotateAngle, Property::RotateAxisX, Property::RotateAxisY, Property::RotateAxisZ}) addPropertyWrite(mask, p);
		return true;
	case CssCompiledKind::Scale:
		for (Property p : {Property::ScalePresent, Property::ScaleX, Property::ScaleY, Property::ScaleZ}) addPropertyWrite(mask, p);
		return true;
	case CssCompiledKind::OriginPair:
		if (compiled.declaration == CssDeclarationId::TransformOrigin) {
			addPropertyWrite(mask, Property::TransformOriginX);
			addPropertyWrite(mask, Property::TransformOriginY);
			return true;
		}
		if (compiled.declaration == CssDeclarationId::PerspectiveOrigin) {
			addPropertyWrite(mask, Property::PerspectiveOriginX);
			addPropertyWrite(mask, Property::PerspectiveOriginY);
			return true;
		}
		return false;
	case CssCompiledKind::Transform:
		if (compiled.declaration == CssDeclarationId::Translate) {
			for (Property p : {Property::TranslatePresent, Property::TranslateX, Property::TranslateY, Property::TranslateZ, Property::TranslateXPercent, Property::TranslateYPercent}) addPropertyWrite(mask, p);
			return true;
		}
		addTransformPropertyWrites(mask);
		return true;
	case CssCompiledKind::Background:
		return false;
	case CssCompiledKind::BackgroundSize:
		mask.addIndex(kVirtualBackgroundSizeWrite);
		return true;
	case CssCompiledKind::BorderShorthand:
		addPropertyWrite(mask, Property::BorderWidth);
		for (int side = 0; side < 4; ++side) addPropertyWrite(mask, static_cast<Property>(static_cast<int>(Property::BorderTopRelief) + side));
		for (int side = 0; side < 4; ++side) addPropertyWrite(mask, borderSideWidthProperty(side));
		addPropertyWrite(mask, Property::BorderColor);
		return true;
	case CssCompiledKind::BorderSideShorthand: {
		const int side = borderSideForDeclaration(compiled.declaration);
		if (side < 0) return false;
		addPropertyWrite(mask, static_cast<Property>(static_cast<int>(Property::BorderTopRelief) + side));
		addPropertyWrite(mask, borderSideWidthProperty(side));
		addPropertyWrite(mask, borderSideColorProperty(side));
		return true;
	}
	case CssCompiledKind::BorderRadius:
		if (compiled.declaration == CssDeclarationId::BorderRadius) {
			for (int corner = 0; corner < GEA_CSS_RADIUS_COUNT; ++corner)
				addPropertyWrite(mask, borderRadiusLengthProperty(corner));
			return true;
		}
		if (compiled.declaration == CssDeclarationId::BorderTopLeftRadius) {
			addPropertyWrite(mask, Property::BorderRadiusTopLeft);
			return true;
		}
		if (compiled.declaration == CssDeclarationId::BorderTopRightRadius) {
			addPropertyWrite(mask, Property::BorderRadiusTopRight);
			return true;
		}
		if (compiled.declaration == CssDeclarationId::BorderBottomRightRadius) {
			addPropertyWrite(mask, Property::BorderRadiusBottomRight);
			return true;
		}
		if (compiled.declaration == CssDeclarationId::BorderBottomLeftRadius) {
			addPropertyWrite(mask, Property::BorderRadiusBottomLeft);
			return true;
		}
		return false;
	case CssCompiledKind::FilterBlur:
		addPropertyWrite(mask, Property::FilterPresent);
		addPropertyWrite(mask, Property::FilterBlur);
		return true;
	case CssCompiledKind::BoxShadow:
		addBoxShadowPropertyWrites(mask);
		return true;
#if GEA_CSS_GRID
	case CssCompiledKind::GridTemplate:
		if (compiled.declaration == CssDeclarationId::GridTemplateColumns) {
			mask.addIndex(kVirtualGridTemplateColumnsWrite);
			return true;
		}
		if (compiled.declaration == CssDeclarationId::GridTemplateRows) {
			mask.addIndex(kVirtualGridTemplateRowsWrite);
			return true;
		}
		return false;
#endif
	case CssCompiledKind::LineHeight:
		addPropertyWrite(mask, Property::LineHeight);
		return true;
	case CssCompiledKind::None:
		return false;
	}
	return false;
}

bool ruleWriteMask(const CssRule &rule, PropertyWriteMask &mask)
{
	if (rule.declaration == CssDeclarationId::Custom) return false;
	const CssCompiledValue *compiled = compiledCssValueForHandle(rule.compiledValue);
	if (!compiled) return false;
	return addCompiledValueWrites(*compiled, mask);
}

void collapseShadowedActiveRuleBucket(ActiveRulePlan::Bucket &bucket)
{
	const auto &ruleList = rules();
	const std::size_t bucketSize = bucket.size();
	if (bucketSize <= 1) return;
	std::uint8_t inlineSkip[64]{};
	std::vector<std::uint8_t> spillSkip;
	std::uint8_t *skip = inlineSkip;
	if (bucketSize > sizeof(inlineSkip) / sizeof(inlineSkip[0])) {
		spillSkip.assign(bucketSize, 0);
		skip = spillSkip.data();
	}

	bool anySkip = false;
	PropertyWriteMask laterWrites;
	for (std::size_t reverseIndex = bucketSize; reverseIndex > 0; --reverseIndex) {
		const std::size_t i = reverseIndex - 1;
		const int ri = bucket.at(i);
		if (ri < 0 || static_cast<std::size_t>(ri) >= ruleList.size()) continue;
		if (static_cast<std::size_t>(ri) >= g_ruleIndex.writeMasks.size()) continue;
		const PropertyWriteMask &writes = g_ruleIndex.writeMasks[static_cast<std::size_t>(ri)];
		if (writes.empty()) continue;
		if (laterWrites.containsAll(writes)) {
			skip[i] = 1;
			anySkip = true;
		} else {
			laterWrites.addAll(writes);
		}
	}
	if (anySkip) compactActiveRuleBucket(bucket, skip);
}

void collapseShadowedActiveRules(ActiveRulePlan &plan)
{
	collapseShadowedActiveRuleBucket(plan.buckets[kActiveMainRule]);
#if GEA_CSS_PSEUDO_ELEMENTS
	collapseShadowedActiveRuleBucket(plan.buckets[kActiveBeforeRule]);
	collapseShadowedActiveRuleBucket(plan.buckets[kActiveAfterRule]);
#endif
#if GEA_CSS_FIRST_LINE
	collapseShadowedActiveRuleBucket(plan.buckets[kActiveFirstLineRule]);
#endif
}

int activeRuleBucketFor(const CssRule &rule)
{
	if (rule.pseudoElement == CssRule::PseudoElement::Unsupported) return -1;
	const bool custom = isCustomRuleProperty(rule);
	switch (rule.pseudoElement) {
	case CssRule::PseudoElement::None:
		return custom ? kActiveMainCustom : kActiveMainRule;
	case CssRule::PseudoElement::Before:
#if GEA_CSS_PSEUDO_ELEMENTS
		return custom ? kActiveBeforeCustom : kActiveBeforeRule;
#else
		return -1;
#endif
	case CssRule::PseudoElement::After:
#if GEA_CSS_PSEUDO_ELEMENTS
		return custom ? kActiveAfterCustom : kActiveAfterRule;
#else
		return -1;
#endif
	case CssRule::PseudoElement::FirstLine:
#if GEA_CSS_FIRST_LINE
		return custom ? kActiveFirstLineCustom : kActiveFirstLineRule;
#else
		return -1;
#endif
	case CssRule::PseudoElement::Unsupported:
		return -1;
	}
	return -1;
}

bool captureRuleCandidateSignature(int selectorNode, RuleCandidateSignature &signature)
{
	const auto &state = treeState();
	if (selectorNode < 0 || selectorNode >= state.nodeCount) return false;
	const NodeClassList &classes = state.classLists[selectorNode];
	if (classes.size() > kRuleCandidateCacheClassCapacity) return false;
	signature = RuleCandidateSignature{};
	signature.classCount = static_cast<std::uint8_t>(classes.size());
	for (std::size_t i = 0; i < classes.size(); ++i)
		signature.classes[i] = classes.at(i);
	sortRuleCandidateSignatureClasses(signature);
	const CssAtomId idAtom = nodeIdAttributeAtom(selectorNode);
	if (idAtom != kInvalidCssAtom && g_ruleIndex.referencedIds.contains(idAtom)) signature.idAtom = idAtom;
	signature.tagId = state.nodes[selectorNode].tag_id;
	signature.root = isRootNode(selectorNode);
	return true;
}

bool candidateSignatureMatches(const RuleCandidateCacheEntry &entry, const RuleCandidateSignature &signature)
{
	if (entry.idAtom != signature.idAtom ||
	    entry.tagId != signature.tagId ||
	    entry.classCount != signature.classCount ||
	    entry.root != signature.root)
		return false;
	for (std::size_t i = 0; i < signature.classCount; ++i)
		if (entry.classes[i] != signature.classes[i]) return false;
	return true;
}

void copyCandidateSignature(RuleCandidateCacheEntry &entry, const RuleCandidateSignature &signature)
{
	entry.idAtom = signature.idAtom;
	entry.tagId = signature.tagId;
	entry.classCount = signature.classCount;
	entry.root = signature.root;
	for (std::size_t i = 0; i < signature.classCount; ++i)
		entry.classes[i] = signature.classes[i];
}

void addRuleCandidateIndex(RuleCandidateList &out,
                           int ruleIndex,
                           std::uint16_t serial,
                           const std::vector<CssRule> &ruleList)
{
	if (ruleIndex < 0 || static_cast<std::size_t>(ruleIndex) >= g_ruleIndex.candidateSeen.size()) return;
	std::uint16_t &seen = g_ruleIndex.candidateSeen[static_cast<std::size_t>(ruleIndex)];
	if (seen == serial) return;
	seen = serial;
	if (static_cast<std::size_t>(ruleIndex) >= ruleList.size()) return;
	out.push_back(ruleIndex);
}

void addRuleCandidateBucket(RuleCandidateList &out,
                            DenseRuleBucketSpan bucket,
                            std::uint16_t serial,
                            const std::vector<CssRule> &ruleList)
{
	if (bucket.empty()) return;
	for (std::size_t i = 0; i < bucket.count; ++i)
		addRuleCandidateIndex(out, bucket.data[i], serial, ruleList);
}

void addRuleCandidateBucket(RuleCandidateList &out,
                            const std::vector<int> &bucket,
                            std::uint16_t serial,
                            const std::vector<CssRule> &ruleList)
{
	for (const int ri : bucket)
		addRuleCandidateIndex(out, ri, serial, ruleList);
}

void sortRuleCandidateListByCascade(RuleCandidateList &candidates)
{
	for (std::size_t i = 1, n = candidates.size(); i < n; ++i) {
		const int rule = candidates[i];
		std::size_t j = i;
		while (j > 0 && cascadeRuleBefore(rule, candidates[j - 1])) {
			candidates[j] = candidates[j - 1];
			--j;
		}
		candidates[j] = rule;
	}
}

void buildRuleCandidatesForSignature(const RuleCandidateSignature &signature, RuleCandidateList &out)
{
	out.clear();
	const auto &ruleList = rules();
	const std::uint16_t serial = nextCandidateCollectSerial();
	for (std::size_t classIndex = 0; classIndex < signature.classCount; ++classIndex) {
		const CssAtomId cls = signature.classes[classIndex];
		addRuleCandidateBucket(out, g_ruleIndex.byClass.get(cls), serial, ruleList);
		addRuleCandidateBucket(out, g_ruleIndex.selByClass.get(cls), serial, ruleList);
	}
	if (signature.idAtom != kInvalidCssAtom)
		addRuleCandidateBucket(out, g_ruleIndex.selById.get(signature.idAtom), serial, ruleList);
	addRuleCandidateBucket(out, g_ruleIndex.byTag.get(signature.tagId), serial, ruleList);
	addRuleCandidateBucket(out, g_ruleIndex.selByTag.get(signature.tagId), serial, ruleList);
	if (signature.root)
		addRuleCandidateBucket(out, g_ruleIndex.selRoot, serial, ruleList);
	addRuleCandidateBucket(out, g_ruleIndex.selAlways, serial, ruleList);
	sortRuleCandidateListByCascade(out);
}

const RuleCandidateCacheEntry *cachedRuleCandidateEntryForSignature(const RuleCandidateSignature &signature)
{
	static constexpr std::size_t kRuleCandidateCacheLimit = 64;
	std::size_t &lastHit = ruleCandidateCacheLastHit();
	if (lastHit < g_ruleIndex.candidateCache.size() &&
	    candidateSignatureMatches(g_ruleIndex.candidateCache[lastHit], signature))
		return &g_ruleIndex.candidateCache[lastHit];
	for (std::size_t i = 0; i < g_ruleIndex.candidateCache.size(); ++i) {
		if (!candidateSignatureMatches(g_ruleIndex.candidateCache[i], signature)) continue;
		lastHit = i;
		return &g_ruleIndex.candidateCache[i];
	}
	// Full: take over the slots in turn, so the shapes of the current screen
	// win over those an earlier screen left behind.
	static std::size_t nextVictim = 0;
	std::size_t slot;
	if (g_ruleIndex.candidateCache.size() < kRuleCandidateCacheLimit) {
		g_ruleIndex.candidateCache.emplace_back();
		slot = g_ruleIndex.candidateCache.size() - 1;
	} else {
		slot = nextVictim;
		nextVictim = (nextVictim + 1) % kRuleCandidateCacheLimit;
	}
	RuleCandidateCacheEntry &entry = g_ruleIndex.candidateCache[slot];
	copyCandidateSignature(entry, signature);
	buildRuleCandidatesForSignature(signature, entry.rules);
	entry.signatureLocal = candidateRulesAreSignatureLocal(entry.rules, rules());
	lastHit = slot;
	return &entry;
}

// False when the rule's selector rejected the node.
bool addCachedActiveCandidateRule(ActiveRulePlan &plan,
                                  int selectorNode,
                                  int ruleIndex,
                                  const std::vector<CssRule> &ruleList,
                                  const std::vector<std::uint8_t> *mediaMatches,
                                  const RuleCandidateSignature *signature = nullptr)
{
	if (ruleIndex < 0 || static_cast<std::size_t>(ruleIndex) >= ruleList.size()) return true;
	if (mediaMatches &&
	    (static_cast<std::size_t>(ruleIndex) >= mediaMatches->size() ||
	     (*mediaMatches)[static_cast<std::size_t>(ruleIndex)] == 0))
		return true;
	const CssRule &rule = ruleList[static_cast<std::size_t>(ruleIndex)];
	if (rule.selectorType == CssRule::SelectorType::Selector) {
		const bool known = static_cast<std::size_t>(ruleIndex) < g_ruleIndex.ruleFlags.size();
		const std::uint8_t flags = known ? g_ruleIndex.ruleFlags[static_cast<std::size_t>(ruleIndex)] : 0;
		if (!(flags & kRuleChainLocal)) g_ruleIndex.planChainLocal = false;
		const bool signatureLocal = known ? (flags & kRuleSignatureLocal) != 0 : selectorRuleIsSignatureLocal(rule);
		if (signature && signatureLocal) {
			if (!selectorRuleMatchesSignature(rule, *signature)) return false;
		} else if (!selectorMatchesPlanNode(rule, selectorNode)) {
			return false;
		}
	}
	const int bucket = activeRuleBucketFor(rule);
	if (bucket >= 0) plan.push(bucket, ruleIndex);
#if GEA_CSS_ANIMATIONS
	if (rule.propertyKind == CssRuleProperty::Animation &&
	    rule.pseudoElement == CssRule::PseudoElement::None)
		plan.push(kActiveAnimation, ruleIndex);
	if ((rule.declaration == CssDeclarationId::Transition || rule.declaration == CssDeclarationId::AnimationPlayState) &&
	    rule.pseudoElement == CssRule::PseudoElement::None) plan.push(kActiveMotion, ruleIndex);
#endif
	return true;
}

// False when the rule's selector rejected the node.
bool addActiveCandidateRule(ActiveRulePlan &plan,
                            int selectorNode,
                            int ruleIndex,
                            std::uint16_t serial,
                            const std::vector<CssRule> &ruleList,
                            const std::vector<std::uint8_t> *mediaMatches)
{
	if (ruleIndex < 0 || static_cast<std::size_t>(ruleIndex) >= g_ruleIndex.candidateSeen.size()) return true;
	std::uint16_t &seen = g_ruleIndex.candidateSeen[static_cast<std::size_t>(ruleIndex)];
	if (seen == serial) return true;
	seen = serial;
	if (static_cast<std::size_t>(ruleIndex) >= ruleList.size()) return true;
	if (mediaMatches &&
	    (static_cast<std::size_t>(ruleIndex) >= mediaMatches->size() ||
	     (*mediaMatches)[static_cast<std::size_t>(ruleIndex)] == 0))
		return true;
	const CssRule &rule = ruleList[static_cast<std::size_t>(ruleIndex)];
	if (rule.selectorType == CssRule::SelectorType::Selector && !selectorMatchesPlanNode(rule, selectorNode)) return false;
	const int bucket = activeRuleBucketFor(rule);
	if (bucket >= 0) plan.push(bucket, ruleIndex);
#if GEA_CSS_ANIMATIONS
	if (rule.propertyKind == CssRuleProperty::Animation &&
	    rule.pseudoElement == CssRule::PseudoElement::None)
		plan.push(kActiveAnimation, ruleIndex);
	if ((rule.declaration == CssDeclarationId::Transition || rule.declaration == CssDeclarationId::AnimationPlayState) &&
	    rule.pseudoElement == CssRule::PseudoElement::None) plan.push(kActiveMotion, ruleIndex);
#endif
	return true;
}

// After a selector rejected rules[i], the number of following entries that
// are the next declarations of the same block (and so rejected as well).
template <typename Rules>
std::size_t rejectedBlockTail(const Rules &rules, std::size_t i, std::size_t count)
{
	std::size_t skip = 0;
	while (i + skip + 1 < count) {
		const int ri = rules[i + skip];
		if (static_cast<std::size_t>(ri) >= g_ruleIndex.ruleFlags.size() ||
		    !(g_ruleIndex.ruleFlags[static_cast<std::size_t>(ri)] & kRuleSamePlanNext) || rules[i + skip + 1] != ri + 1)
			break;
		++skip;
	}
	return skip;
}

void addActiveCandidateRuleBucket(ActiveRulePlan &plan,
                                  int selectorNode,
                                  DenseRuleBucketSpan bucket,
                                  std::uint16_t serial,
                                  const std::vector<CssRule> &ruleList,
                                  const std::vector<std::uint8_t> *mediaMatches)
{
	if (bucket.empty()) return;
	for (std::size_t i = 0; i < bucket.count; ++i)
		if (!addActiveCandidateRule(plan, selectorNode, bucket.data[i], serial, ruleList, mediaMatches))
			i += rejectedBlockTail(bucket.data, i, bucket.count);
}

void addActiveCandidateRuleBucket(ActiveRulePlan &plan,
                                  int selectorNode,
                                  const std::vector<int> &bucket,
                                  std::uint16_t serial,
                                  const std::vector<CssRule> &ruleList,
                                  const std::vector<std::uint8_t> *mediaMatches)
{
	if (bucket.empty()) return;
	for (std::size_t i = 0; i < bucket.size(); ++i)
		if (!addActiveCandidateRule(plan, selectorNode, bucket[i], serial, ruleList, mediaMatches))
			i += rejectedBlockTail(bucket, i, bucket.size());
}

void buildActiveRulePlanForNode(int selectorNode, ActiveRulePlan &plan)
{
	plan.clear();
	rebuildRuleIndexIfNeeded();
	if (g_ruleIndex.hasMediaConditions) rebuildRuleMediaCacheIfNeeded();
	const auto &state = treeState();
	if (selectorNode < 0 || selectorNode >= state.nodeCount) return;
	if (isAnonymousTextNode(state.nodes[selectorNode])) return;
	nextPlanMatchSerial();
	g_ruleIndex.planFiltered = g_ancestorFilter.covers(selectorNode);
	const auto &ruleList = rules();
	const std::vector<std::uint8_t> *mediaMatches =
	    g_ruleIndex.hasMediaConditions ? &g_ruleIndex.mediaMatches : nullptr;
	RuleCandidateSignature signature;
	if (captureRuleCandidateSignature(selectorNode, signature)) {
		int chainClass = -1;
		if (g_ruleIndex.planFiltered) {
			chainClass = g_sharedPlans.chainClass(g_ancestorFilter.topClass(), signature);
			g_ancestorFilter.noteClass(selectorNode, chainClass);
		}
		if (const ActiveRulePlanCacheEntry *cachedPlan = cachedActiveRulePlanForSignature(signature)) {
			setActiveRulePlanFromCache(plan, *cachedPlan);
			return;
		}
		if (g_classRecomputeDepth > 1) chainClass = -1;
		if (chainClass >= 0) {
			if (const ActiveRulePlanCacheEntry *shared = g_sharedPlans.find(chainClass)) {
				setActiveRulePlanFromCache(plan, *shared);
				return;
			}
		}
		if (const RuleCandidateCacheEntry *candidateEntry = cachedRuleCandidateEntryForSignature(signature)) {
			g_ruleIndex.planChainLocal = true;
			const RuleCandidateList &candidates = candidateEntry->rules;
			for (std::size_t i = 0, n = candidates.size(); i < n; ++i)
				if (!addCachedActiveCandidateRule(plan, selectorNode, candidates[i], ruleList, mediaMatches, &signature))
					i += rejectedBlockTail(candidates, i, n);
			collapseShadowedActiveRules(plan);
			if (candidateEntry->signatureLocal)
				storeActiveRulePlanForSignature(signature, plan);
			else if (chainClass >= 0 && g_ruleIndex.planChainLocal)
				g_sharedPlans.store(chainClass, plan);
			return;
		}
	}
	const std::uint16_t serial = nextCandidateCollectSerial();
	const NodeClassList &classes = state.classLists[selectorNode];
	for (std::size_t classIndex = 0, classCount = classes.size(); classIndex < classCount; ++classIndex) {
		const CssAtomId cls = classes.at(classIndex);
		addActiveCandidateRuleBucket(plan, selectorNode, g_ruleIndex.byClass.get(cls), serial, ruleList, mediaMatches);
		addActiveCandidateRuleBucket(plan, selectorNode, g_ruleIndex.selByClass.get(cls), serial, ruleList, mediaMatches);
	}
	const CssAtomId idAtom = nodeIdAttributeAtom(selectorNode);
	if (idAtom != kInvalidCssAtom)
		addActiveCandidateRuleBucket(plan, selectorNode, g_ruleIndex.selById.get(idAtom), serial, ruleList, mediaMatches);
	const int16_t nodeTag = state.nodes[selectorNode].tag_id;
	addActiveCandidateRuleBucket(plan, selectorNode, g_ruleIndex.byTag.get(nodeTag), serial, ruleList, mediaMatches);
	addActiveCandidateRuleBucket(plan, selectorNode, g_ruleIndex.selByTag.get(nodeTag), serial, ruleList, mediaMatches);
	if (isRootNode(selectorNode))
		addActiveCandidateRuleBucket(plan, selectorNode, g_ruleIndex.selRoot, serial, ruleList, mediaMatches);
	addActiveCandidateRuleBucket(plan, selectorNode, g_ruleIndex.selAlways, serial, ruleList, mediaMatches);
	sortActiveRulePlanByCascade(plan);
	collapseShadowedActiveRules(plan);
}

bool applyCachedStyleApplyOpWithSource(NodeHandle node,
                                       std::uint16_t handle,
                                       std::uint16_t compiledValue,
                                       StyleApplicationSource source)
{
	if (!node || handle == kNoCachedStyleApplyOp) return false;
	const auto &ops = cachedStyleApplyOps();
	if (handle >= ops.size()) return false;
	const CachedStyleApplyOp &op = ops[handle];
	switch (op.kind) {
	case CachedStyleApplyOpKind::Noop:
		return true;
	case CachedStyleApplyOpKind::Transform: {
		setStyleValue(node, Property::TransformTranslateOuterAxes, op.values[1], source);
		setStyleValue(node, Property::TransformPresent, op.values[0], source);
		if (applyTransformSlotsFast(node, op.transform, source)) return true;
		TransformComponents transform;
		transform.hasRotateX = op.values[0] != 0;
		transform.translateOuterAxes = op.values[1];
		transform.rotateX = op.transform[0];
		transform.rotateY = op.transform[1];
		transform.rotateZ = op.transform[2];
		transform.translateX = op.transform[3];
		transform.translateY = op.transform[4];
		transform.translateZ = op.transform[5];
		transform.translateXPercent = op.transform[6];
		transform.translateYPercent = op.transform[7];
		transform.scaleX = op.transform[8];
		transform.scaleY = op.transform[9];
		transform.scaleZ = op.transform[10];
		if (!applyTransformComponentsFast(node, transform, source))
			setTransformComponents(node, transform, source);
		return true;
	}
	case CachedStyleApplyOpKind::CompiledTransform: {
		const CssCompiledValue *compiled = compiledCssValueForHandle(compiledValue);
		if (!compiled || compiled->kind != CssCompiledKind::Transform) return false;
		const TransformComponents transform = transformFromCompiled(*compiled, node.id());
		if (compiled->declaration == CssDeclarationId::Translate) { setIndividualTranslation(node, transform, source); return true; }
		if (!applyTransformComponentsFast(node, transform, source))
			setTransformComponents(node, transform, source);
		return true;
	}
	case CachedStyleApplyOpKind::Color:
		return applyCompiledColorValue(node,
		                               static_cast<CssDeclarationId>(op.declaration),
		                               op.values[0],
		                               op.values[1],
		                               op.values[2],
		                               source);
	case CachedStyleApplyOpKind::ColorVar: {
		ResolvedCompiledCssColor color;
		const bool hasFallback = op.values[3] >= 0;
		if (!resolveCompiledColorRef(node.id(),
		                             static_cast<CssAtomId>(op.values[0]),
		                             hasFallback ? 1 : 0,
		                             op.values[1],
		                             static_cast<style_color_t>(op.values[2]),
		                             static_cast<std::uint8_t>(hasFallback ? op.values[3] : 0),
		                             color))
			return false;
		return applyCompiledColorValue(node,
		                               static_cast<CssDeclarationId>(op.declaration),
		                               color.styleColor,
		                               color.nativeColor,
		                               color.alpha,
		                               source);
	}
	case CachedStyleApplyOpKind::Background:
	case CachedStyleApplyOpKind::StaticBackground:
		return applyCompiledBackgroundValue(node, op.values[0], static_cast<CssDeclarationId>(op.declaration), source);
	case CachedStyleApplyOpKind::BackgroundSize: {
		const int nodeId = node.id();
		auto &state = treeState();
		if (nodeId < 0 || nodeId >= state.nodeCount) return true;
		Node &target = state.nodes[nodeId];
		if (rstyle(target.computedStyle()).bg_grid_axes == 0) return true;
		RareStyle &rs = rstyleMut(target.mutableStyle());
#if GEA_EMBEDDED_RENDERER_LINEAR_GRADIENTS || GEA_EMBEDDED_RENDERER_RADIAL_GRADIENTS
		if (op.values[0] > 0) rs.bg_grid_step_x = static_cast<std::uint16_t>(op.values[0]);
		if (op.values[1] > 0) rs.bg_grid_step_y = static_cast<std::uint16_t>(op.values[1]);
#endif
		markNodeDisplayCommandsDirtyForStyleApply(nodeId);
		return true;
	}
	case CachedStyleApplyOpKind::GridTemplate: {
		const CssCompiledGridTemplate *grid =
		    compiledCssGridTemplateForHandle(static_cast<std::uint16_t>(op.values[0]));
		if (!grid) return false;
		const auto declaration = static_cast<CssDeclarationId>(op.declaration);
		if (declaration == CssDeclarationId::GridTemplateColumns) {
			applyCompiledGridTemplateValue(node, *grid, true);
			return true;
		}
		if (declaration == CssDeclarationId::GridTemplateRows) {
			applyCompiledGridTemplateValue(node, *grid, false);
			return true;
		}
		return false;
	}
	case CachedStyleApplyOpKind::RuntimeLength:
		return applyRuntimeLengthValue(node,
		                               static_cast<CssDeclarationId>(op.declaration),
		                               loadCachedLengthSpec(op, 0),
		                               source);
	case CachedStyleApplyOpKind::RuntimeSize:
		return applyRuntimeSizeValue(node,
		                             static_cast<CssDeclarationId>(op.declaration),
		                             loadCachedLengthSpec(op, 0),
		                             source);
	case CachedStyleApplyOpKind::RuntimePositionOffset:
		return applyRuntimePositionOffsetValue(node,
		                                       static_cast<CssDeclarationId>(op.declaration),
		                                       loadCachedLengthSpec(op, 0),
		                                       source);
	case CachedStyleApplyOpKind::RuntimeBackgroundSize:
		return applyRuntimeBackgroundSizeValue(node,
		                                       loadCachedLengthSpec(op, 0),
		                                       loadCachedLengthSpec(op, 2));
	case CachedStyleApplyOpKind::RuntimeFlex:
		return applyRuntimeFlexValue(node,
		                             op.values[0],
		                             op.values[1],
		                             1, // RuntimeFlex is emitted only for an authored basis; slot 2 holds its float bits.
		                             loadCachedLengthSpec(op, 2),
		                             source);
	case CachedStyleApplyOpKind::RuntimeFlexBasis:
		return applyRuntimeFlexBasisValue(node, 1, loadCachedLengthSpec(op, 0), source);
	case CachedStyleApplyOpKind::RuntimeBorderShorthand:
		return applyRuntimeBorderShorthandValue(node,
		                                        loadCachedLengthSpec(op, 0),
		                                        op.values[2],
		                                        op.values[3],
		                                        op.borderRelief,
		                                        source);
	case CachedStyleApplyOpKind::RuntimeBorderSideShorthand:
		return applyRuntimeBorderSideShorthandValue(node,
		                                            static_cast<CssDeclarationId>(op.declaration),
		                                            loadCachedLengthSpec(op, 0),
		                                            op.values[2],
		                                            op.values[3],
		                                            op.borderRelief,
		                                            source);
	case CachedStyleApplyOpKind::RuntimeFilterBlur:
		return applyRuntimeFilterBlurValue(node,
		                                   static_cast<std::uint8_t>(op.values[0]),
		                                   loadCachedLengthSpec(op, 1),
		                                   source);
	case CachedStyleApplyOpKind::RuntimeLineHeight:
		return applyRuntimeLineHeightValue(node,
		                                   static_cast<std::uint8_t>(op.values[0]),
		                                   loadCachedLengthSpec(op, 1),
		                                   source);
	case CachedStyleApplyOpKind::CompiledLength:
		if (const CssCompiledValue *compiled = compiledCssValueForHandle(compiledValue))
			return applyCompiledLengthValue(node, *compiled, source);
		return false;
	case CachedStyleApplyOpKind::CompiledSize:
		if (const CssCompiledValue *compiled = compiledCssValueForHandle(compiledValue))
			return applyCompiledSizeValue(node, *compiled, source);
		return false;
	case CachedStyleApplyOpKind::CompiledPositionOffset:
		if (const CssCompiledValue *compiled = compiledCssValueForHandle(compiledValue))
			return applyCompiledPositionOffsetValue(node, *compiled, source);
		return false;
	case CachedStyleApplyOpKind::CompiledBox:
		if (const CssCompiledValue *compiled = compiledCssValueForHandle(compiledValue))
			return applyCompiledBoxValue(node, *compiled, source);
		return false;
	case CachedStyleApplyOpKind::CompiledBackgroundSize:
		if (const CssCompiledValue *compiled = compiledCssValueForHandle(compiledValue))
			return applyCompiledBackgroundSizeValue(node, *compiled);
		return false;
	case CachedStyleApplyOpKind::CompiledFlex:
		if (const CssCompiledValue *compiled = compiledCssValueForHandle(compiledValue))
			return applyCompiledFlexValue(node, *compiled, source);
		return false;
	case CachedStyleApplyOpKind::CompiledFlexBasis:
		if (const CssCompiledValue *compiled = compiledCssValueForHandle(compiledValue))
			return applyCompiledFlexBasisValue(node, *compiled, source);
		return false;
	case CachedStyleApplyOpKind::CompiledBorderShorthand:
		if (const CssCompiledValue *compiled = compiledCssValueForHandle(compiledValue))
			return applyCompiledBorderShorthandValue(node, *compiled, source);
		return false;
	case CachedStyleApplyOpKind::CompiledBorderSideShorthand:
		if (const CssCompiledValue *compiled = compiledCssValueForHandle(compiledValue))
			return applyCompiledBorderSideShorthandValue(node, *compiled, source);
		return false;
	case CachedStyleApplyOpKind::CompiledBorderRadius:
		if (const CssCompiledValue *compiled = compiledCssValueForHandle(compiledValue))
			return applyCompiledBorderRadiusValue(node, *compiled, source);
		return false;
	case CachedStyleApplyOpKind::CompiledFilterBlur:
		if (const CssCompiledValue *compiled = compiledCssValueForHandle(compiledValue))
			return applyCompiledFilterBlurValue(node, *compiled, source);
		return false;
	case CachedStyleApplyOpKind::CompiledBoxShadow:
		if (const CssCompiledValue *compiled = compiledCssValueForHandle(compiledValue))
			return applyCompiledBoxShadowValue(node, *compiled, source);
		return false;
	case CachedStyleApplyOpKind::CompiledLineHeight:
		if (const CssCompiledValue *compiled = compiledCssValueForHandle(compiledValue))
			return applyCompiledLineHeightValue(node, *compiled, source);
		return false;
	case CachedStyleApplyOpKind::DirectProperties:
		if (source == StyleApplicationSource::ClassRule) {
			auto &state = treeState();
			if (state.styleInvalidationSuppressionDepth > 0) {
				const int nodeId = node.id();
				if (nodeId < 0 || nodeId >= state.nodeCount) return true;
				Node &target = state.nodes[nodeId];
				for (std::uint8_t i = 0; i < op.propertyCount; ++i) {
					const int propertyIndex = op.properties[i];
					if (propertyIndex < 0 || propertyIndex >= static_cast<int>(Property::Count)) return false;
					if (!setClassRuleValueFastUnchecked(target, static_cast<Property>(propertyIndex), op.values[i])) return false;
				}
				return true;
			}
		}
		for (std::uint8_t i = 0; i < op.propertyCount; ++i) {
			const int propertyIndex = op.properties[i];
			if (propertyIndex < 0 || propertyIndex >= static_cast<int>(Property::Count)) return false;
			setStyleValue(node, static_cast<Property>(propertyIndex), op.values[i], source);
		}
		return true;
	}
	return false;
}

void applyCachedRuleWithSource(NodeHandle node, const CachedRuleApply &op, StyleApplicationSource source)
{
	if (applyCachedStyleApplyOpWithSource(node, op.styleOp, op.compiledValue, source)) return;
	if (!node || op.ruleIndex == kNoCachedRuleIndex) return;
	const auto &ruleList = rules();
	if (op.ruleIndex >= ruleList.size()) return;
	const CssRule &rule = ruleList[op.ruleIndex];
	const CssCompiledValue *compiled = compiledCssValueForHandle(op.compiledValue);
	applyRulePropertyWithCompiledValue(node, rule, compiled, source);
}

bool setsFontMetrics(CssDeclarationId declaration)
{
	return declaration == CssDeclarationId::Font || declaration == CssDeclarationId::FontFamily ||
	       declaration == CssDeclarationId::FontSize || declaration == CssDeclarationId::FontWeight || declaration == CssDeclarationId::FontStretch;
}

void applyActiveRuleSpanToNode(int node, const ActiveRulePlan &plan, int bucketId, int metricsOnly = 0)
{
	// The first pass also settles the writing mode and direction that
	// flow-relative properties map with (flowRelativeDeclaration).
	auto matchesMetrics = [metricsOnly](CssDeclarationId declaration) {
		return metricsOnly == 1 ? setsFontMetrics(declaration) || declaration == CssDeclarationId::WritingMode || declaration == CssDeclarationId::Direction
		    : declaration == CssDeclarationId::Font || declaration == CssDeclarationId::LineHeight;
	};
	const NodeHandle nodeHandle(node);
	if (!nodeHandle) return;
	if (plan.cachedEntry) {
		const CachedRuleApplyBucketSpan bucket = activeRulePlanCachedRuleSpan(plan, bucketId);
		for (std::size_t i = 0; i < bucket.count; ++i) {
			if (metricsOnly && (bucket.data[i].ruleIndex >= rules().size() ||
			    !matchesMetrics(rules()[bucket.data[i].ruleIndex].declaration))) continue;
			applyCachedRuleWithSource(nodeHandle, bucket.data[i], StyleApplicationSource::ClassRule);
		}
		return;
	}

	const auto &ruleList = rules();
	const DenseRuleBucketSpan bucket = activeRulePlanBucketSpan(plan, bucketId);
	for (std::size_t i = 0; i < bucket.count; ++i) {
		const int ri = bucket.data[i];
		if (ri < 0 || static_cast<std::size_t>(ri) >= ruleList.size()) continue;
		const CssRule &rule = ruleList[static_cast<std::size_t>(ri)];
		if (metricsOnly && !matchesMetrics(rule.declaration)) continue;
		const std::uint16_t styleOp =
		    static_cast<std::size_t>(ri) < g_ruleIndex.styleOps.size()
		        ? g_ruleIndex.styleOps[static_cast<std::size_t>(ri)]
		        : cachedStyleApplyOpForCompiledValue(compiledCssValueForHandle(rule.compiledValue));
		if (applyCachedStyleApplyOpWithSource(nodeHandle, styleOp, rule.compiledValue, StyleApplicationSource::ClassRule)) continue;
		const CssCompiledValue *compiled = compiledCssValueForHandle(rule.compiledValue);
		applyRulePropertyWithCompiledValue(nodeHandle, rule, compiled, StyleApplicationSource::ClassRule);
	}
}

void applyActiveRuleSpansToNode(int node, const ActiveRulePlan &plan, int customBucket, int ruleBucket)
{
#if GEA_CSS_CUSTOM_PROPERTIES
	applyActiveRuleSpanToNode(node, plan, customBucket);
#else
	(void)customBucket;
#endif
	// Resolve the font cascade before any property consumes its metrics. Keep
	// the winning font fixed while replaying the ordinary cascade so intervening
	// font declarations cannot change the basis of a padding/line-height/length.
	applyActiveRuleSpanToNode(node, plan, ruleBucket, true);
	if (const NodeRareData *rd = rareDataFor(node))
		for (std::size_t i = 0; i < rd->inlineStyles.size(); ++i) {
			const auto &entry = rd->inlineStyles.at(i);
			if (isFontMetricProperty(entry.property) || entry.property == Property::WritingMode || entry.property == Property::Direction)
				Tree::instance().setStyleFromClass(node, entry.property, entry.value);
		}
	const int previousFontNode = g_resolvedFontNode;
	g_resolvedFontNode = node;
	// Inherited unitless numbers are resolved against this element's final font.
	// Lengths and percentages inherit their already-computed pixel value.
	auto &style = treeState().nodes[node].mutableStyle();
#if GEA_CSS_LINE_HEIGHT
	if (style.line_height_multiplier >= 0)
		style.line_height = resolveLineHeightMultiplier(node, style.line_height_multiplier);
#endif
	// lh consumers need the winning line-height, evaluated using the final font.
	applyActiveRuleSpanToNode(node, plan, ruleBucket, 2);
	if (const NodeRareData *rd = rareDataFor(node))
		for (std::size_t i = 0; i < rd->inlineStyles.size(); ++i) {
			const auto &entry = rd->inlineStyles.at(i);
			if (isLineHeightProperty(entry.property)) Tree::instance().setStyleFromClass(node, entry.property, entry.value);
		}
	const int previousLineHeightNode = g_resolvedLineHeightNode;
	g_resolvedLineHeightNode = node;
	applyActiveRuleSpanToNode(node, plan, ruleBucket);
	g_resolvedLineHeightNode = previousLineHeightNode;
	g_resolvedFontNode = previousFontNode;
}

void applyFirstLineBackground(int node, const ActiveRulePlan &plan)
{
#if GEA_CSS_FIRST_LINE
	NodeRareData *rare = rareDataFor(node);
	const FirstLineBackground previous = rare ? rare->firstLineBackground : FirstLineBackground{};
	const FirstLineText previousText = rare ? rare->firstLineText : FirstLineText{};
	if (rare) {
		rare->firstLineBackground = FirstLineBackground{};
		rare->firstLineText = FirstLineText{};
	}
	// The first line's text styles change its runs' sizes: lay out again.
	struct TextChange {
		int node;
		const FirstLineText &previous;
		~TextChange()
		{
			const NodeRareData *now = rareDataFor(node);
			if (!(previous == (now ? now->firstLineText : FirstLineText{}))) {
				Tree::instance().nodes()[node].render.layout_dirty = 1;
				Tree::instance().markDisplayListDirty();
			}
		}
	} textChange{node, previousText};
	const Node &target = Tree::instance().node(node);
	if (LayoutEngine::isCssInlineLevelBox(target)) return;
	const DenseRuleBucketSpan bucket = activeRulePlanBucketSpan(plan, kActiveFirstLineRule);
	const CachedRuleApplyBucketSpan cachedBucket = plan.cachedEntry
	    ? activeRulePlanCachedRuleSpan(plan, kActiveFirstLineRule)
	    : CachedRuleApplyBucketSpan{};
	if ((!plan.cachedEntry && bucket.empty()) || (plan.cachedEntry && cachedBucket.count == 0)) return;
	if (!rare) rare = &ensureRareData(node);
	auto applyRule = [&](int ri, std::uint16_t compiledHandle) {
		if (ri < 0 || static_cast<std::size_t>(ri) >= rules().size()) return;
		const CssRule &rule = rules()[static_cast<std::size_t>(ri)];
		const CssCompiledValue *compiled = compiledCssValueForHandle(compiledHandle);
		if (!compiled) return;
		// Text styles the first line's runs take (layout applies them).
		FirstLineText &text = rare->firstLineText;
		if (rule.declaration == CssDeclarationId::Color && compiled->kind == CssCompiledKind::Color) {
			text.color = static_cast<style_color_t>(compiled->values[1]);
			text.alpha = static_cast<std::uint8_t>(compiled->values[2]);
			text.hasColor = true;
			return;
		}
		if (rule.declaration == CssDeclarationId::FontWeight && compiled->kind == CssCompiledKind::Number) {
			text.fontWeight = static_cast<std::int16_t>(compiled->values[0]);
			return;
		}
		if (rule.declaration == CssDeclarationId::FontSize && compiled->kind == CssCompiledKind::Length) {
			const CssLengthSpec &length = compiled->lengths[0];
			const int own = Tree::instance().node(node).computedStyle().font_size;
			const int size = length.unit == CssLengthUnit::Percent ? static_cast<int>(std::lround(own * length.value / 100.0))
			                                                       : resolveCompiledLengthForNode(length, node, LengthAxis::None);
			if (size > 0) text.fontSize = static_cast<std::int16_t>(std::min(size, 32767));
			return;
		}
		if (rule.declaration != CssDeclarationId::Background &&
		    rule.declaration != CssDeclarationId::BackgroundColor) return;
		if (compiled->kind == CssCompiledKind::Color) {
			rare->firstLineBackground.color = static_cast<style_color_t>(compiled->values[1]);
			rare->firstLineBackground.alpha = static_cast<std::uint8_t>(compiled->values[2]);
			rare->firstLineBackground.hasColor = true;
		} else if (compiled->kind == CssCompiledKind::ColorVar) {
			const CssAtomId atom = static_cast<CssAtomId>(compiled->values[0]);
			if (const NodeCustomProperty *entry = lookupCustomPropertyEntry(node, atom)) {
				CachedCssColor color;
				if (entry->hasColor()) {
					color.nativeColor = entry->colorNative;
					color.alpha = entry->colorAlpha;
					color.valid = true;
				} else {
					color = cachedCssColorForValue(*entry->value);
				}
				if (color.valid) {
					rare->firstLineBackground.color = color.nativeColor;
					rare->firstLineBackground.alpha = color.alpha;
					rare->firstLineBackground.hasColor = true;
				}
			} else if (compiled->aux != 0) {
				rare->firstLineBackground.color = static_cast<style_color_t>(compiled->values[2]);
				rare->firstLineBackground.alpha = static_cast<std::uint8_t>(compiled->values[3]);
				rare->firstLineBackground.hasColor = true;
			}
		} else if (compiled->kind == CssCompiledKind::Background) {
			const CssCompiledBackground *background = compiledCssBackgroundForHandle(
			    static_cast<std::uint16_t>(compiled->values[0]));
			if (background) {
				rare->firstLineBackground.color = StyleValues::pixelFromStyleValue(background->colorStyle);
				rare->firstLineBackground.alpha = background->colorAlpha;
				rare->firstLineBackground.hasColor = background->colorAlpha != 0;
			}
		}
	};
	if (plan.cachedEntry) {
		for (std::size_t i = 0; i < cachedBucket.count; ++i)
			applyRule(cachedBucket.data[i].ruleIndex, cachedBucket.data[i].compiledValue);
	} else {
		for (std::size_t i = 0; i < bucket.count; ++i) {
			const int ri = bucket.data[i];
			if (ri < 0 || static_cast<std::size_t>(ri) >= rules().size()) continue;
			applyRule(ri, rules()[static_cast<std::size_t>(ri)].compiledValue);
		}
	}
	if (previous.hasColor == rare->firstLineBackground.hasColor &&
	    previous.color == rare->firstLineBackground.color &&
	    previous.alpha == rare->firstLineBackground.alpha) {
		rare->firstLineBackground.lineY = previous.lineY;
		rare->firstLineBackground.lineHeight = previous.lineHeight;
		rare->firstLineBackground.lineContextNode = previous.lineContextNode;
		rare->firstLineBackground.lineValid = previous.lineValid;
	}
#else
	(void)node;
	(void)plan;
#endif
}

#if GEA_CSS_PSEUDO_ELEMENTS
void syncPseudoElementsForNode(int node, const ActiveRulePlan &plan)
{
	const struct {
		CssRule::PseudoElement pseudo;
		int customBucket;
		int ruleBucket;
	} pseudoBuckets[] = {
	    {CssRule::PseudoElement::Before, kActiveBeforeCustom, kActiveBeforeRule},
	    {CssRule::PseudoElement::After, kActiveAfterCustom, kActiveAfterRule},
	};
	for (const auto &entry : pseudoBuckets) {
		const bool hasMatchingRule = plan.has(entry.customBucket) || plan.has(entry.ruleBucket);
		if (!hasMatchingRule) {
			const int stalePseudoNode = findPseudoChild(node, entry.pseudo);
			if (stalePseudoNode >= 0) Tree::instance().removeNode(stalePseudoNode);
			continue;
		}
		const int pseudoNode = ensurePseudoChild(node, entry.pseudo);
		if (pseudoNode < 0) continue;
		if (NodeRareData *rd = rareDataFor(pseudoNode)) rd->customProperties.clear();
		clearCustomPropertyLookupCache();
		int16_t staleRareStyle = treeState().nodes[pseudoNode].computedStyle().rare_style;
		Tree::instance().resetStyleForClassRecompute(pseudoNode);
		if (staleRareStyle >= 0 && treeState().nodes[pseudoNode].computedStyle().rare_style != staleRareStyle)
			releaseRareStyle(staleRareStyle);
		applyInheritedStyleDefaults(pseudoNode);
		applyDefaultStyleOverrides(pseudoNode);
		applyActiveRuleSpansToNode(pseudoNode, plan, entry.customBucket, entry.ruleBucket);
		replayInlineStyles(pseudoNode);
	}
}

#endif

void recomputeNodeClassStyles(int node)
{
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return;
	++g_classRecomputeDepth;

	const ComputedStyle beforeStyle = state.nodes[node].computedStyle();
#if GEA_CSS_FIRST_LINE
	const FirstLineBackground beforeFirstLine = rareDataFor(node)
	    ? rareDataFor(node)->firstLineBackground : FirstLineBackground{};
#endif
	int16_t staleRareStyle = beforeStyle.rare_style;
	const int beforeImageId = state.nodes[node].image_id;
	gea::framework::graphics::ImageReference previousImage(beforeImageId);
	state.styleInvalidationSuppressionDepth++;
	// Record this node's custom-property dependencies fresh (lookupCustomProperty
	// appends into g_nodeRefs[g_recordingNode] for every var() resolved here,
	// including the node's pseudo-elements via syncPseudoElementsForNode below).
#if GEA_CSS_CUSTOM_PROPERTIES
	const int prevRecordingNode = g_recordingNode;
	g_recordingNode = node;
#endif
#if GEA_CSS_CUSTOM_PROPERTIES
	if (node >= 0 && node < kMaxNodes) g_nodeRefs[node].clearForRecompute();
#elif GEA_EMBEDDED_SHARED_STYLES
	state.nodes[node].class_style_tracked = true;
#else
	g_nodeStyleTracked[node] = true;
#endif
#if GEA_RECPROF
	g_profNodes++;
	int64_t _t = recNow();
#endif
	if (NodeRareData *rd = rareDataFor(node)) rd->customProperties = rd->inlineCustomProperties;
	clearCustomPropertyLookupCache();
	Tree::instance().resetStyleForClassRecompute(node);
	applyInheritedStyleDefaults(node);
	applyDefaultStyleOverrides(node);
#if GEA_RECPROF
	g_profResetUs += recNow() - _t;
	_t = recNow();
#endif
	ActiveRulePlan activePlan;
	buildActiveRulePlanForNode(node, activePlan);
#if GEA_RECPROF
	g_profCandUs += recNow() - _t;
	_t = recNow();
#endif
	applyActiveRuleSpansToNode(node, activePlan, kActiveMainCustom, kActiveMainRule);
#if GEA_RECPROF
	g_profApplyUs += recNow() - _t;
	_t = recNow();
#endif
	replayInlineStyles(node);
#if GEA_CSS_FIRST_LINE
	applyFirstLineBackground(node, activePlan);
	const FirstLineBackground afterFirstLine = rareDataFor(node)
	    ? rareDataFor(node)->firstLineBackground : FirstLineBackground{};
	const bool firstLineChanged = beforeFirstLine.hasColor != afterFirstLine.hasColor ||
	                              beforeFirstLine.color != afterFirstLine.color ||
	                              beforeFirstLine.alpha != afterFirstLine.alpha;
#else
	constexpr bool firstLineChanged = false;
#endif
	// Inline overrides store expression handles, not a newly evaluated pixel
	// value. Seed used edges before diffing so custom/font changes schedule
	// layout even when the expression handle itself is unchanged.
#if GEA_CSS_BOX_EXPRESSIONS
	resolveLayoutBoxLengths(node, percentBasisForNode(node, LengthAxis::Horizontal));
#endif
#if GEA_CSS_ANIMATIONS
	primeCssAnimationsForNode(node, &activePlan);
	primeCssTransitionsForNode(node, beforeStyle, activePlan);
#endif
	// A runtime `src` attribute's image id is NOT class-derived, so the reset
	// above must not lose it: restore it unless a class rule supplied its own
	// image. (Re-resolving from the attribute instead would re-read and
	// re-decode the file — e.g. a full-page EPUB cover from the SD card — on
	// every recompute of the node or any ancestor.)
#if GEA_UI_IMAGE_NODES
	if (state.nodes[node].type == NodeType::Image && state.nodes[node].image_id < 0 &&
	    beforeImageId >= 0 && Tree::instance().hasAttribute(node, "src")) {
		gea::framework::graphics::ImageStore::instance().retain(beforeImageId);
		state.nodes[node].image_id = beforeImageId;
	}
#endif
	state.styleInvalidationSuppressionDepth--;
	markClassRecomputeStyleDiff(node, beforeStyle, beforeImageId, firstLineChanged);
	if (staleRareStyle >= 0 && state.nodes[node].computedStyle().rare_style != staleRareStyle)
		releaseRareStyle(staleRareStyle);
#if GEA_RECPROF
	g_profMiscUs += recNow() - _t;
	_t = recNow();
#endif
#if GEA_CSS_PSEUDO_ELEMENTS
	if (!isGeneratedPseudoNode(state.nodes[node]) &&
	    (g_ruleIndex.hasPseudoElementRules || nodeHasGeneratedPseudoChild(node)))
		syncPseudoElementsForNode(node, activePlan);
#endif
#if GEA_RECPROF
	g_profPseudoUs += recNow() - _t;
#endif
	state.nodes[node].internComputedStyle();
#if GEA_CSS_CUSTOM_PROPERTIES
	g_recordingNode = prevRecordingNode;
#endif
	--g_classRecomputeDepth;
}

// When set (during the initial app mount), per-op class-style recomputes are
// deferred. Otherwise every setTagName / setClassName / appendChild re-walks the
// growing subtree against every CSS rule, which is O(nodes^2 x rules) over a
// mount — pathological for a large tree + large stylesheet (e.g. the weather
// app: 34s of CPU). endStyleMountBatch() clears this and runs a single
// recomputeAllClassStyles() pass, which produces identical final styles (it is
// the same pass the resize path already uses).
bool g_styleMountBatchActive = false;
// Roots whose subtree recompute was deferred while a batch is active. Processed
// (deduped + ancestor-subsumed) by endStyleMountBatch into the minimum set of
// subtree recomputes. This coalesces a burst of class changes — an app mount, or
// a reactive update like a city switch that flips a near-root class plus a few
// descendant classes — from N full/overlapping recomputes into one pass.
std::vector<int> g_pendingRecomputeRoots;

// `filtered`: the ancestor key filter holds node's ancestors, so node goes on
// top of it for its children.
void recomputeSubtreeWalk(int node, bool filtered)
{
	auto &state = treeState();
	recomputeNodeClassStyles(node);
	const bool entered = filtered && g_ancestorFilter.push(node);
	for (int child = state.nodes[node].first_child; child >= 0; child = state.nodes[child].next_sibling) {
		if (isGeneratedPseudoNode(state.nodes[child])) continue;
		recomputeSubtreeWalk(child, entered);
	}
	if (entered) g_ancestorFilter.pop();
}

void recomputeSubtreeClassStyles(int node)
{
	if (g_styleMountBatchActive) {
		g_pendingRecomputeRoots.push_back(node);
		return;
	}
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return;
	// A walk started from inside another leaves that walk's filter alone.
	if (g_ancestorFilter.active()) {
		recomputeSubtreeWalk(node, false);
		return;
	}
	rebuildRuleIndexIfNeeded();
	g_sharedPlans.clear();
	g_ancestorFilter.begin(node);
	recomputeSubtreeWalk(node, true);
	g_ancestorFilter.end();
	g_sharedPlans.clear();
}

void recomputeDescendantClassStyles(int node)
{
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return;
	for (int child = state.nodes[node].first_child; child >= 0; child = state.nodes[child].next_sibling) {
		if (isGeneratedPseudoNode(state.nodes[child])) continue;
		recomputeSubtreeClassStyles(child);
	}
}

// --- Incremental subtree recompute ----------------------------------------
// Computed parent values consumed by descendants, either implicitly (see
// applyInheritedStyleDefaults) or via explicit border-width inheritance.
struct ParentStyleSnapshot {
	style_color_t text_color;
#if GEA_CSS_TEXT_ALPHA
	std::uint8_t text_alpha;
#else
	static constexpr std::uint8_t text_alpha = 255;
#endif
#if GEA_CSS_FONT_STRETCH
	std::int16_t font_stretch;
#else
	static constexpr std::int16_t font_stretch = 1000;
#endif
	std::int16_t font_id;
	decltype(ComputedStyle::font_size) font_size;
#if GEA_CSS_FONT_WEIGHT
	std::int16_t font_weight;
#else
	static constexpr std::int16_t font_weight = 400;
#endif
#if GEA_CSS_LINE_HEIGHT
	decltype(ComputedStyle::line_height) line_height;
#else
	static constexpr std::int16_t line_height = 0;
#endif
#if GEA_CSS_LINE_HEIGHT_MULTIPLIER
	std::int32_t line_height_multiplier;
#else
	static constexpr std::int32_t line_height_multiplier = -1;
#endif
#if GEA_CSS_TEXT_ALIGN
	std::uint8_t text_align;
#else
	static constexpr std::uint8_t text_align = 0;
#endif
	std::uint8_t text_align_last;
	std::uint8_t text_wrap_style;
#if GEA_CSS_TEXT_FILL_COLOR
	std::uint8_t text_fill_set, text_fill_alpha;
	style_color_t text_fill_color;
#endif
#if GEA_CSS_TEXT_EMPHASIS
	std::uint8_t text_emphasis;
	style_color_t text_emphasis_color;
#endif
#if GEA_CSS_TEXT_TRANSFORM
	std::uint8_t text_transform;
#else
	static constexpr std::uint8_t text_transform = 0;
#endif
#if GEA_CSS_LETTER_SPACING
	std::int16_t letter_spacing;
#else
	static constexpr std::int16_t letter_spacing = 0;
#endif
#if GEA_CSS_WHITE_SPACE
	std::uint8_t white_space;
#else
	static constexpr std::uint8_t white_space = 0;
#endif
#if GEA_CSS_VISIBILITY
	std::uint8_t visibility;
#else
	static constexpr std::uint8_t visibility = 0;
#endif
#if GEA_CSS_SIDE_BORDERS
	std::array<int, 4> border_widths;
#else
	std::array<std::remove_cv_t<decltype(ComputedStyle::border_width)>, 1> border_widths;
#endif
};

ParentStyleSnapshot snapshotParentStyle(const ComputedStyle &s)
{
	ParentStyleSnapshot out;
	out.text_color = s.text_color;
#if GEA_CSS_TEXT_ALPHA
	out.text_alpha = s.text_alpha;
#endif
	out.font_id = s.font_id;
	out.font_size = s.font_size;
#if GEA_CSS_FONT_WEIGHT
	out.font_weight = s.font_weight;
#endif
#if GEA_CSS_FONT_STRETCH
	out.font_stretch = s.font_stretch;
#endif
#if GEA_CSS_LINE_HEIGHT
	out.line_height = s.line_height;
#endif
#if GEA_CSS_LINE_HEIGHT_MULTIPLIER
	out.line_height_multiplier = s.line_height_multiplier;
#endif
#if GEA_CSS_TEXT_ALIGN
	out.text_align = s.text_align;
#endif
	out.text_align_last = s.text_align_last;
	out.text_wrap_style = s.text_wrap_style;
#if GEA_CSS_TEXT_FILL_COLOR
	out.text_fill_set = s.text_fill_set;
	out.text_fill_alpha = s.text_fill_alpha;
	out.text_fill_color = s.text_fill_color;
#endif
#if GEA_CSS_TEXT_EMPHASIS
	out.text_emphasis = s.text_emphasis;
	out.text_emphasis_color = s.text_emphasis_color;
#endif
#if GEA_CSS_TEXT_TRANSFORM
	out.text_transform = s.text_transform;
#endif
#if GEA_CSS_LETTER_SPACING
	out.letter_spacing = s.letter_spacing;
#endif
#if GEA_CSS_WHITE_SPACE
	out.white_space = s.white_space;
#endif
#if GEA_CSS_VISIBILITY
	out.visibility = s.visibility;
#endif
#if GEA_CSS_SIDE_BORDERS
	using BorderWidthCell = decltype(out.border_widths)::value_type;
	out.border_widths = {static_cast<BorderWidthCell>(computedBorderWidth(s, 0)), static_cast<BorderWidthCell>(computedBorderWidth(s, 1)),
	                    static_cast<BorderWidthCell>(computedBorderWidth(s, 2)), static_cast<BorderWidthCell>(computedBorderWidth(s, 3))};
#else
	out.border_widths = {static_cast<decltype(out.border_widths)::value_type>(computedBorderWidth(s, 0))};
#endif
	return out;
}

bool parentStylesDiffer(const ParentStyleSnapshot &a, const ParentStyleSnapshot &b)
{
	return a.text_color != b.text_color || a.text_alpha != b.text_alpha || a.font_id != b.font_id || a.font_size != b.font_size ||
	       a.font_weight != b.font_weight ||
	    a.font_stretch != b.font_stretch || a.line_height != b.line_height || a.line_height_multiplier != b.line_height_multiplier ||
	       a.text_align != b.text_align || a.text_align_last != b.text_align_last || a.text_wrap_style != b.text_wrap_style || a.text_transform != b.text_transform ||
	       a.letter_spacing != b.letter_spacing ||
#if GEA_CSS_TEXT_FILL_COLOR
	       a.text_fill_set != b.text_fill_set || a.text_fill_alpha != b.text_fill_alpha || a.text_fill_color != b.text_fill_color ||
#endif
#if GEA_CSS_TEXT_EMPHASIS
	       a.text_emphasis != b.text_emphasis || a.text_emphasis_color != b.text_emphasis_color ||
#endif
	       a.white_space != b.white_space || a.visibility != b.visibility || a.border_widths != b.border_widths;
}

inline void listInsertUnique(CssAtomSmallList &v, CssAtomId s)
{
	v.insertUnique(s);
}

inline void listErase(CssAtomSmallList &v, CssAtomId s)
{
	v.erase(s);
}

// True if any of the node's current classes (or its tag) is used as an ancestor
// matcher in some complex selector — so a change to this node's class set could
// flip which rules its DESCENDANTS match.
bool classChangeAffectsDescendants(int node)
{
	if (g_ruleIndex.ancestorClasses.empty() && g_ruleIndex.ancestorTags.empty()) return false;
	const auto &state = treeState();
	const NodeClassList &classes = state.classLists[node];
	for (std::size_t classIndex = 0, classCount = classes.size(); classIndex < classCount; ++classIndex) {
		const CssAtomId cls = classes.at(classIndex);
		if (g_ruleIndex.ancestorClasses.contains(cls)) return true;
	}
	return g_ruleIndex.ancestorTags.contains(state.nodes[node].tag_id);
}

struct NodeClassSnapshot {
	// Use the existing whole-source class bound. Unproven/native builds keep
	// the historical eight-token scratch; overflow still works in every build.
	static constexpr std::size_t kInlineCount =
	    GEA_UI_CLASS_INLINE_TOKENS < 4 ? GEA_UI_CLASS_INLINE_TOKENS : 8;

	CssAtomId inlineTokens[kInlineCount]{};
	CssAtomId *spillTokens = nullptr;
	std::size_t count = 0;

	NodeClassSnapshot() = default;
	explicit NodeClassSnapshot(const NodeClassList &classes) { capture(classes); }
	NodeClassSnapshot(const NodeClassSnapshot &) = delete;
	NodeClassSnapshot &operator=(const NodeClassSnapshot &) = delete;

	~NodeClassSnapshot()
	{
		delete[] spillTokens;
	}

	void capture(const NodeClassList &classes)
	{
		delete[] spillTokens;
		spillTokens = nullptr;
		count = classes.size();
		CssAtomId *out = count > kInlineCount ? (spillTokens = new CssAtomId[count]) : inlineTokens;
		for (std::size_t i = 0; i < count; ++i)
			out[i] = classes.at(i);
	}

	CssAtomId at(std::size_t index) const
	{
		return spillTokens ? spillTokens[index] : inlineTokens[index];
	}
};

// A class mutation changes a + or ~ match only through a class it added or
// removed: the tag and the classes present both before and after stay as
// they were, so they cannot flip a sibling selector.
bool classTokensTouchSiblingSelectors(const NodeClassSnapshot &oldTokens, const NodeClassList &current)
{
	rebuildRuleIndexIfNeeded();
	if (!g_ruleIndex.hasSiblingRules) return false;
	auto inOld = [&](CssAtomId token) {
		for (std::size_t i = 0; i < oldTokens.count; ++i)
			if (oldTokens.at(i) == token) return true;
		return false;
	};
	auto inCurrent = [&](CssAtomId token) {
		for (std::size_t i = 0, n = current.size(); i < n; ++i)
			if (current.at(i) == token) return true;
		return false;
	};
	for (std::size_t i = 0; i < oldTokens.count; ++i)
		if (!inCurrent(oldTokens.at(i)) && g_ruleIndex.siblingClasses.contains(oldTokens.at(i))) return true;
	for (std::size_t i = 0, n = current.size(); i < n; ++i)
		if (!inOld(current.at(i)) && g_ruleIndex.siblingClasses.contains(current.at(i))) return true;
	return false;
}

bool classTokensTouchAncestorSelectors(const NodeClassSnapshot &oldTokens, const NodeClassList &current)
{
	if (g_ruleIndex.ancestorClasses.empty()) return false;
	for (std::size_t i = 0; i < oldTokens.count; ++i) {
		const CssAtomId token = oldTokens.at(i);
		if (g_ruleIndex.ancestorClasses.contains(token)) return true;
	}
	for (std::size_t classIndex = 0, classCount = current.size(); classIndex < classCount; ++classIndex) {
		const CssAtomId token = current.at(classIndex);
		if (g_ruleIndex.ancestorClasses.contains(token)) return true;
	}
	return false;
}

struct CustomPropertyFingerprint {
	CssAtomId nameId = kInvalidCssAtom;
	CssAtomId valueAtom = kInvalidCssAtom;
	NodeCustomProperty::ColorValue colorStyle = 0;
	NodeCustomProperty::ColorValue colorNative = 0;
#if GEA_CSS_CUSTOM_PROPERTY_LENGTHS
	float lengthValue = 0.0f;
#endif
	std::uint8_t colorAlpha = 255;
#if GEA_CSS_CUSTOM_PROPERTY_LENGTHS
	std::uint8_t lengthUnit = 0;
#endif
	std::uint8_t flags = 0;
	bool valueEmpty = true;
	bool exact = true;
};

CustomPropertyFingerprint customPropertyFingerprint(const NodeCustomProperty &property)
{
	CustomPropertyFingerprint out;
	out.nameId = property.nameId;
	out.valueEmpty = property.value->empty();
	out.valueAtom = property.valueAtom;
	out.colorStyle = property.colorStyle;
	out.colorNative = property.colorNative;
#if GEA_CSS_CUSTOM_PROPERTY_LENGTHS
	out.lengthValue = property.lengthValue;
	out.lengthUnit = property.lengthUnit;
#endif
	out.colorAlpha = property.colorAlpha;
	out.flags = property.flags;
	out.exact = out.valueEmpty || out.valueAtom != kInvalidCssAtom;
	return out;
}

bool customPropertyFingerprintEqualsValue(const CustomPropertyFingerprint &before,
                                          const NodeCustomProperty &after)
{
	if (before.nameId != after.nameId) return false;
	if (before.flags != after.flags) return false;
	if ((before.flags & 1u) != 0 &&
	    (before.colorStyle != after.colorStyle ||
	     before.colorNative != after.colorNative ||
	     before.colorAlpha != after.colorAlpha))
		return false;
#if GEA_CSS_CUSTOM_PROPERTY_LENGTHS
	if ((before.flags & 2u) != 0 &&
	    (before.lengthUnit != after.lengthUnit ||
	     std::fabs(static_cast<double>(before.lengthValue) -
	               static_cast<double>(after.lengthValue)) >= 0.0001))
		return false;
#endif
	if (!before.exact) return false;  // conservative: recompute descendants rather than risk a stale var().
	if (before.valueEmpty) return after.value->empty();
	if (after.value->empty()) return false;
	return after.valueAtom == before.valueAtom && after.valueAtom != kInvalidCssAtom;
}

struct CustomPropertySnapshot {
	static constexpr std::uint8_t kInlineCount = 4;
	CustomPropertyFingerprint inlineEntries[kInlineCount]{};
	CustomPropertyFingerprint *spillEntries = nullptr;
	std::size_t spillCount = 0;
	std::size_t spillCapacity = 0;
	std::uint8_t inlineCount = 0;
	bool spilled = false;

	CustomPropertySnapshot() = default;
	CustomPropertySnapshot(const CustomPropertySnapshot &) = delete;
	CustomPropertySnapshot &operator=(const CustomPropertySnapshot &) = delete;

	~CustomPropertySnapshot()
	{
		delete[] spillEntries;
	}

	void add(const NodeCustomProperty &property)
	{
		const CustomPropertyFingerprint fingerprint = customPropertyFingerprint(property);
		if (!spilled && inlineCount < kInlineCount) {
			inlineEntries[inlineCount++] = fingerprint;
			return;
		}
		if (!spilled) {
			spillCapacity = kInlineCount * 2;
			spillEntries = new CustomPropertyFingerprint[spillCapacity];
			for (std::size_t i = 0; i < inlineCount; ++i)
				spillEntries[i] = inlineEntries[i];
			spillCount = inlineCount;
			spilled = true;
		}
		if (spillCount >= spillCapacity) {
			const std::size_t nextCapacity = spillCapacity ? spillCapacity * 2 : kInlineCount * 2;
			auto *next = new CustomPropertyFingerprint[nextCapacity];
			for (std::size_t i = 0; i < spillCount; ++i)
				next[i] = spillEntries[i];
			delete[] spillEntries;
			spillEntries = next;
			spillCapacity = nextCapacity;
		}
		spillEntries[spillCount++] = fingerprint;
	}

	std::size_t size() const { return spilled ? spillCount : inlineCount; }
	const CustomPropertyFingerprint &at(std::size_t index) const
	{
		return spilled ? spillEntries[index] : inlineEntries[index];
	}

	const CustomPropertyFingerprint *find(CssAtomId nameId) const
	{
		for (std::size_t i = 0, n = size(); i < n; ++i) {
			const auto &entry = at(i);
			if (entry.nameId == nameId) return &entry;
		}
		return nullptr;
	}
};

void snapshotCustomProperties(const NodeRareData *rareData, CustomPropertySnapshot &snapshot)
{
	if (!rareData) return;
	for (const auto &property : rareData->customProperties.values)
		snapshot.add(property);
}

void noteClassMutationForIncremental(int node, const NodeClassSnapshot &oldTokens)
{
	g_ancestorFilter.invalidate();
	const auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return;
	// A + or ~ selector keyed on a class this mutation added or removed
	// restyles the siblings after this node.
	if (classTokensTouchSiblingSelectors(oldTokens, state.classLists[node]))
		StyleSheet::instance().recomputeSiblingsFrom(state.nodes[node].next_sibling);
	if (!g_styleMountBatchActive) return;
	rebuildRuleIndexIfNeeded();
	if (classTokensTouchAncestorSelectors(oldTokens, state.classLists[node]))
		g_forceFullSubtreeMark.insert(node);
}

// Recompute `node` only if it is directly changed, inherits a changed value, or
// references a custom property whose resolved value changed; otherwise keep its
// existing (still-correct) computed style. `changedAbove` carries the names of
// custom properties whose value differs for this node vs the previous recompute;
// `forceByParent` is set when an ancestor's inheritable values changed;
// `forceSubtree` is set (and stays set for all descendants) when an ancestor's
// class change could alter descendant selector matches.
void recomputeNodeIncremental(int node, const CssAtomSmallList &changedAbove, bool forceByParent,
                              bool forceSubtree, const DenseNodeMark &pending)
{
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return;
	if (isGeneratedPseudoNode(state.nodes[node])) return;

#if GEA_CSS_CUSTOM_PROPERTIES
	const NodeCustomPropRefs &refs = g_nodeRefs[node];
	const bool tracked = refs.tracked;
	const bool referencesChanged = refs.touches(changedAbove);
#else
#if GEA_EMBEDDED_SHARED_STYLES
	const bool tracked = state.nodes[node].class_style_tracked;
#else
	const bool tracked = g_nodeStyleTracked[node];
#endif
	constexpr bool referencesChanged = false;
#endif
	const bool directlyChanged = pending.contains(node);
	// A never-recorded node (e.g. freshly created this batch) must recompute — we
	// have no dependency info to justify skipping it.
	const bool forceFull = g_forceFullSubtreeMark.contains(node);
	const bool mustRecompute = forceByParent || forceSubtree || forceFull || directlyChanged || referencesChanged || !tracked;
	// A node whose class change could flip a descendant-combinator match forces its
	// whole subtree (descendant selector matches may have changed). g_forceFullSubtreeMark
	// is the precise signal (captured at setClassName with both old+new classes);
	// classChangeAffectsDescendants is a current-class fallback for other paths.
	const bool childForceSubtree =
	    forceSubtree || forceFull || (directlyChanged && classChangeAffectsDescendants(node));

	CssAtomSmallList changedForChildren = changedAbove;
	bool inheritablesChanged = false;

	if (mustRecompute) {
#if GEA_INCREMENTAL_VERIFY
		g_incrRecomputedNodes.insert(node);
#endif
		const ParentStyleSnapshot before = snapshotParentStyle(state.nodes[node].computedStyle());
		CustomPropertySnapshot beforeCustom;
		snapshotCustomProperties(rareDataFor(node), beforeCustom);
		recomputeNodeClassStyles(node);
		inheritablesChanged = parentStylesDiffer(before, snapshotParentStyle(state.nodes[node].computedStyle()));
		// Reconcile the cascaded custom-property set for descendants: a (re)defined
		// property whose value changed is now changed for them; one whose value is
		// unchanged shadows any same-named change from above; a removed one un-shadows.
		static const NodeCustomPropertyStore::Values kNoCustomProps;
		const NodeRareData *rdCustomAfter = rareDataFor(node);
		const auto &afterCustom = rdCustomAfter ? rdCustomAfter->customProperties.values : kNoCustomProps;
		for (const auto &kv : afterCustom) {
			const CustomPropertyFingerprint *old = beforeCustom.find(kv.nameId);
			if (!old || !customPropertyFingerprintEqualsValue(*old, kv)) listInsertUnique(changedForChildren, kv.nameId);
			else listErase(changedForChildren, kv.nameId);
		}
		for (std::size_t i = 0, n = beforeCustom.size(); i < n; ++i) {
			const CustomPropertyFingerprint &b = beforeCustom.at(i);
			bool stillDefined = false;
			for (const auto &kv : afterCustom)
				if (kv.nameId == b.nameId) { stillDefined = true; break; }
			if (!stillDefined) listInsertUnique(changedForChildren, b.nameId);
		}
	} else {
		// Skipped: style + custom properties unchanged. Any property this node defines
		// shadows a same-named change from above with its (unchanged) value.
		if (const NodeRareData *rd = rareDataFor(node))
			for (const auto &kv : rd->customProperties.values)
				listErase(changedForChildren, kv.nameId);
	}

	for (int child = state.nodes[node].first_child; child >= 0; child = state.nodes[child].next_sibling) {
		if (isGeneratedPseudoNode(state.nodes[child])) continue;
		recomputeNodeIncremental(child, changedForChildren, inheritablesChanged, childForceSubtree, pending);
	}
}

void recomputeSubtreeIncremental(int root, const DenseNodeMark &pending)
{
	// The root is a directly-changed node, so it always recomputes; its custom-prop
	// and inheritable diffs seed the descendant walk.
	recomputeNodeIncremental(root, CssAtomSmallList{}, /*forceByParent=*/true, /*forceSubtree=*/false, pending);
}

#if GEA_INCREMENTAL_VERIFY
void collectSubtreeStyles(int node, std::vector<int> &ids, std::vector<ComputedStyle> &styles, std::vector<int> &imageIds)
{
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return;
	ids.push_back(node);
	styles.push_back(state.nodes[node].computedStyle());
	imageIds.push_back(state.nodes[node].image_id);
	for (int child = state.nodes[node].first_child; child >= 0; child = state.nodes[child].next_sibling)
		collectSubtreeStyles(child, ids, styles, imageIds);
}
#endif

void syncNodeClassAttribute(int node)
{
	// No-op: the class is no longer mirrored into the attribute table — doing so
	// would force a rare-data block onto every styled node, defeating the sparse
	// attribute storage. getAttribute("class") reads the dense NodeClassList
	// directly (see Tree::getAttribute). Kept as a no-op so call sites are intact.
	(void)node;
}

void recomputeAllClassStyles()
{
	auto &state = treeState();
#if GEA_CSS_CUSTOM_PROPERTIES
	g_nodeRefOverflow.clear();
#endif
	clearCustomPropertyLookupCache();
#if GEA_CSS_CUSTOM_PROPERTIES
	for (auto &refs : g_nodeRefs) refs.reset();
#elif GEA_EMBEDDED_SHARED_STYLES
	for (auto &node : treeState().nodes) node.class_style_tracked = false;
#else
	std::fill(std::begin(g_nodeStyleTracked), std::end(g_nodeStyleTracked), false);
#endif
	for (int i = 0; i < state.nodeCount; i++) {
		if (state.nodes[i].parent < 0) recomputeSubtreeClassStyles(i);
	}
}

int g_ruleRegistrationBatchDepth = 0;
bool g_ruleRegistrationRulesChanged = false;
bool g_ruleRegistrationKeyframesChanged = false;

void flushRuleRegistrationBatch()
{
	if (g_ruleRegistrationKeyframesChanged) {
		invalidateKeyframeRuleIndex();
		g_ruleRegistrationKeyframesChanged = false;
	}
	if (g_ruleRegistrationRulesChanged) {
		invalidateRuleIndex();
		recomputeAllClassStyles();
		g_ruleRegistrationRulesChanged = false;
	}
}

void noteStyleRuleRegistrationChanged()
{
	if (g_ruleRegistrationBatchDepth > 0) {
		g_ruleRegistrationRulesChanged = true;
		return;
	}
	invalidateRuleIndex();
	recomputeAllClassStyles();
}

void noteKeyframeRuleRegistrationChanged()
{
	if (g_ruleRegistrationBatchDepth > 0) {
		g_ruleRegistrationKeyframesChanged = true;
		return;
	}
	invalidateKeyframeRuleIndex();
}

#if GEA_CSS_ANIMATIONS
std::vector<std::string> splitCssTokens(const std::string &value)
{
	std::vector<std::string> out;
	std::size_t i = 0;
	while (i < value.size()) {
		while (i < value.size() && static_cast<unsigned char>(value[i]) <= ' ') ++i;
		const std::size_t start = i;
		int depth = 0;
		while (i < value.size()) {
			const char c = value[i];
			if (c == '(') depth++;
			else if (c == ')' && depth > 0) depth--;
			else if (static_cast<unsigned char>(c) <= ' ' && depth == 0) break;
			++i;
		}
		if (i > start) out.push_back(value.substr(start, i - start));
	}
	return out;
}

bool parseTimeMs(const std::string &token, std::uint32_t &out)
{
	const std::string lower = toLowerAscii(trimCssValue(token));
	if (lower.size() < 2) return false;
	char *end = nullptr;
	const double amount = std::strtod(lower.c_str(), &end);
	if (end == lower.c_str()) return false;
	const std::string unit = trimCssValue(std::string(end));
	if (unit == "ms") {
		out = static_cast<std::uint32_t>(std::max(0, roundToInt(amount)));
		return true;
	}
	if (unit == "s") {
		out = static_cast<std::uint32_t>(std::max(0, roundToInt(amount * 1000.0)));
		return true;
	}
	return false;
}

gea::css::Easing easingFromCss(const std::string &token)
{
	const std::string name = toLowerAscii(trimCssValue(token));
	if (name == "linear") return gea::css::Easing::linear();
	if (name == "ease") return gea::css::Easing::ease();
	if (name == "ease-in") return gea::css::Easing::easeIn();
	if (name == "ease-out") return gea::css::Easing::easeOut();
	if (name == "ease-in-out") return gea::css::Easing::easeInOut();
	if (startsWith(name, "steps(")) {
		const int n = static_cast<int>(std::strtol(functionInner(name, "steps").c_str(), nullptr, 10));
		return gea::css::Easing::steps(n > 0 ? n : 1);
	}
	if (startsWith(name, "cubic-bezier(")) {
		const auto parts = splitTopLevel(functionInner(name, "cubic-bezier"), ',');
		if (parts.size() == 4) {
			return gea::css::Easing::cubicBezier(std::strtod(parts[0].c_str(), nullptr),
			                                    std::strtod(parts[1].c_str(), nullptr),
			                                    std::strtod(parts[2].c_str(), nullptr),
			                                    std::strtod(parts[3].c_str(), nullptr));
		}
	}
	return gea::css::Easing::ease();
}

struct CssAnimationSpec {
	CssAtomId nameAtom = kInvalidCssAtom;
	std::uint32_t durationMs = 0;
	std::uint32_t delayMs = 0;
	int iterations = 1;
	gea::css::Direction direction = gea::css::Direction::Normal;
	gea::css::Fill fill = gea::css::Fill::None;
	gea::css::Easing easing = gea::css::Easing::ease();
	bool valid = false;
};

struct NodeCssAnimation {
	int node;
	CssAnimationSpec spec;
	std::uint32_t startMs = 0;
	bool started = false;
	std::vector<int> handles;
	bool paused = false;
	std::uint32_t pauseMs = 0;
};

// Only nodes with animation declarations occupy storage. Style recomputation
// enrolls new nodes; the frame clock starts pending tracks once, without a
// full-tree scan or restarting existing timelines on unrelated renders.
std::vector<NodeCssAnimation> &nodeCssAnimations()
{
	static std::vector<NodeCssAnimation> animations;
	return animations;
}

std::uint32_t g_cssAnimationNowMs = 0;

bool sameAnimationSpec(const CssAnimationSpec &a, const CssAnimationSpec &b)
{
	return a.nameAtom == b.nameAtom && a.durationMs == b.durationMs &&
	       a.delayMs == b.delayMs && a.iterations == b.iterations &&
	       a.direction == b.direction && a.fill == b.fill && a.easing == b.easing;
}

void cancelNodeCssAnimation(int node)
{
	auto &animations = nodeCssAnimations();
	for (auto it = animations.begin(); it != animations.end(); ++it) {
		if (it->node != node) continue;
		for (int handle : it->handles) gea::css::AnimationEngine::instance().cancel(handle);
		animations.erase(it);
		return;
	}
}

CssAnimationSpec parseAnimationShorthand(const std::string &value)
{
	CssAnimationSpec spec;
	bool sawDuration = false;
	bool sawName = false;
	for (const auto &tokenRaw : splitCssTokens(value)) {
		const std::string token = trimCssValue(tokenRaw);
		const std::string lower = toLowerAscii(token);
		std::uint32_t timeMs = 0;
		if (parseTimeMs(lower, timeMs)) {
			if (!sawDuration) {
				spec.durationMs = timeMs;
				sawDuration = true;
			} else {
				spec.delayMs = timeMs;
			}
			continue;
		}
		if (lower == "infinite") {
			spec.iterations = -1;
			continue;
		}
		char *end = nullptr;
		const long count = std::strtol(lower.c_str(), &end, 10);
		if (end && *end == '\0' && count >= 0) {
			spec.iterations = static_cast<int>(count);
			continue;
		}
		if (lower == "reverse") {
			spec.direction = gea::css::Direction::Reverse;
			continue;
		}
		if (lower == "alternate") {
			spec.direction = gea::css::Direction::Alternate;
			continue;
		}
		if (lower == "alternate-reverse") {
			spec.direction = gea::css::Direction::AlternateReverse;
			continue;
		}
		if (lower == "forwards") {
			spec.fill = gea::css::Fill::Forwards;
			continue;
		}
		if (lower == "backwards") {
			spec.fill = gea::css::Fill::Backwards;
			continue;
		}
		if (lower == "both") {
			spec.fill = gea::css::Fill::Both;
			continue;
		}
		if (lower == "linear" || lower == "ease" || lower == "ease-in" ||
		    lower == "ease-out" || lower == "ease-in-out" ||
		    startsWith(lower, "steps(") || startsWith(lower, "cubic-bezier(")) {
			spec.easing = easingFromCss(token);
			continue;
		}
		if (lower == "normal" || lower == "running" || lower == "none") continue;
		if (!sawName) {
			sawName = true;
			spec.nameAtom = internCssAtom(token);
		}
	}
	spec.valid = spec.nameAtom != kInvalidCssAtom && spec.durationMs > 0;
	return spec;
}

std::vector<CssAnimationSpec> &compiledCssAnimationSpecs()
{
	static std::vector<CssAnimationSpec> specs;
	return specs;
}

gea::css::Direction staticAnimationDirection(StaticStyleAnimationDirection direction)
{
	switch (direction) {
	case StaticStyleAnimationDirection::Normal: return gea::css::Direction::Normal;
	case StaticStyleAnimationDirection::Reverse: return gea::css::Direction::Reverse;
	case StaticStyleAnimationDirection::Alternate: return gea::css::Direction::Alternate;
	case StaticStyleAnimationDirection::AlternateReverse: return gea::css::Direction::AlternateReverse;
	}
	return gea::css::Direction::Normal;
}

gea::css::Fill staticAnimationFill(StaticStyleAnimationFill fill)
{
	switch (fill) {
	case StaticStyleAnimationFill::None: return gea::css::Fill::None;
	case StaticStyleAnimationFill::Forwards: return gea::css::Fill::Forwards;
	case StaticStyleAnimationFill::Backwards: return gea::css::Fill::Backwards;
	case StaticStyleAnimationFill::Both: return gea::css::Fill::Both;
	}
	return gea::css::Fill::None;
}

gea::css::Easing staticAnimationEasing(StaticStyleAnimationEasing easing)
{
	switch (easing.kind) {
	case StaticStyleAnimationEasingKind::Linear: return gea::css::Easing::linear();
	case StaticStyleAnimationEasingKind::Ease: return gea::css::Easing::ease();
	case StaticStyleAnimationEasingKind::EaseIn: return gea::css::Easing::easeIn();
	case StaticStyleAnimationEasingKind::EaseOut: return gea::css::Easing::easeOut();
	case StaticStyleAnimationEasingKind::EaseInOut: return gea::css::Easing::easeInOut();
	case StaticStyleAnimationEasingKind::CubicBezier:
		return gea::css::Easing::cubicBezier(easing.x1, easing.y1, easing.x2, easing.y2);
	case StaticStyleAnimationEasingKind::Steps:
		return gea::css::Easing::steps(easing.steps > 0 ? easing.steps : 1);
	}
	return gea::css::Easing::ease();
}

std::uint16_t storeStaticAnimationSpec(const char *name,
                                       std::uint32_t durationMs,
                                       std::uint32_t delayMs,
                                       int iterations,
                                       StaticStyleAnimationDirection direction,
                                       StaticStyleAnimationFill fill,
                                       StaticStyleAnimationEasing easing)
{
	if (!name || !*name || durationMs == 0) return kNoCompiledCssAnimationSpec;
	auto &specs = compiledCssAnimationSpecs();
	if (specs.size() >= kNoCompiledCssAnimationSpec) return kNoCompiledCssAnimationSpec;
	CssAnimationSpec spec;
	spec.nameAtom = internCssAtom(name);
	spec.durationMs = durationMs;
	spec.delayMs = delayMs;
	spec.iterations = iterations;
	spec.direction = staticAnimationDirection(direction);
	spec.fill = staticAnimationFill(fill);
	spec.easing = staticAnimationEasing(easing);
	spec.valid = true;
	specs.push_back(spec);
	return static_cast<std::uint16_t>(specs.size() - 1);
}

CssRule makeStaticAnimationCssRule(StaticStyleSelectorKind selectorKind,
                                   const char *selector,
                                   const char *name,
                                   std::uint32_t durationMs,
                                   std::uint32_t delayMs,
                                   int iterations,
                                   StaticStyleAnimationDirection direction,
                                   StaticStyleAnimationFill fill,
                                   StaticStyleAnimationEasing easing,
                                   const char *media)
{
	CssRule rule = makeStaticCompiledCssRule(selectorKind,
	                                        selector,
	                                        CssRuleProperty::Animation,
	                                        CssDeclarationId::Animation,
	                                        kNoCompiledCssValue,
	                                        media);
	rule.compiledAnimationSpec = storeStaticAnimationSpec(name,
	                                                     durationMs,
	                                                     delayMs,
	                                                     iterations,
	                                                     direction,
	                                                     fill,
	                                                     easing);
	return rule;
}

std::uint16_t compileCssAnimationSpec(const CssText &rawValue)
{
	if (rawValue.empty() || rawValue.hasVarReference()) return kNoCompiledCssAnimationSpec;
	const CssAnimationSpec spec = parseAnimationShorthand(rawValue.trimmedStr());
	if (!spec.valid) return kNoCompiledCssAnimationSpec;
	auto &specs = compiledCssAnimationSpecs();
	if (specs.size() >= kNoCompiledCssAnimationSpec) return kNoCompiledCssAnimationSpec;
	specs.push_back(spec);
	return static_cast<std::uint16_t>(specs.size() - 1);
}

const CssAnimationSpec *compiledCssAnimationSpecForHandle(std::uint16_t handle)
{
	const auto &specs = compiledCssAnimationSpecs();
	return handle < specs.size() ? &specs[handle] : nullptr;
}

CssAnimationSpec animationSpecForNode(int node)
{
	CssAnimationSpec spec;
	rebuildRuleIndexIfNeeded();
	const auto &list = rules();
	for (const int ri : g_ruleIndex.animationRules) {
		const CssRule &rule = list[ri];
		if (!ruleMediaMatchesIndex(ri) || !ruleMatchesNode(rule, node)) continue;
		if (const CssAnimationSpec *compiled = compiledCssAnimationSpecForHandle(rule.compiledAnimationSpec))
			spec = *compiled;
		else
			spec = parseAnimationShorthand(cssRuleTextForHandle(rule.valueText).str());
	}
	return spec;
}

CssAnimationSpec animationSpecForNodeFromActivePlan(const ActiveRulePlan &plan)
{
	CssAnimationSpec spec;
	if (plan.cachedEntry) {
		const CachedRuleApplyBucketSpan bucket = activeRulePlanCachedRuleSpan(plan, kActiveAnimation);
		const auto &list = rules();
		for (std::size_t i = 0; i < bucket.count; ++i) {
			const std::uint16_t ri = bucket.data[i].ruleIndex;
			if (ri == kNoCachedRuleIndex || ri >= list.size()) continue;
			const CssRule &rule = list[ri];
			if (const CssAnimationSpec *compiled = compiledCssAnimationSpecForHandle(rule.compiledAnimationSpec))
				spec = *compiled;
			else
				spec = parseAnimationShorthand(cssRuleTextForHandle(rule.valueText).str());
		}
		return spec;
	}

	const auto &list = rules();
	const DenseRuleBucketSpan bucket = activeRulePlanBucketSpan(plan, kActiveAnimation);
	for (std::size_t i = 0; i < bucket.count; ++i) {
		const int ri = bucket.data[i];
		if (ri < 0 || static_cast<std::size_t>(ri) >= list.size()) continue;
		const CssRule &rule = list[ri];
		if (const CssAnimationSpec *compiled = compiledCssAnimationSpecForHandle(rule.compiledAnimationSpec))
			spec = *compiled;
		else
			spec = parseAnimationShorthand(cssRuleTextForHandle(rule.valueText).str());
	}
	return spec;
}

double currentStyleValue(const ComputedStyle &style, Property property)
{
	switch (property) {
#if GEA_CSS_TRANSFORMS
	case Property::TransformRotate: return static_cast<double>(rstyle(style).transform_rotate) / 10.0;
	case Property::TransformRotateX: return static_cast<double>(rstyle(style).transform_rotate_x) / 10.0;
	case Property::TransformRotateY: return static_cast<double>(rstyle(style).transform_rotate_y) / 10.0;
	case Property::TransformTranslateOuterAxes: return rstyle(style).transform_translate_outer_axes;
	case Property::RotateAngle: return static_cast<double>(rstyle(style).rotate_angle) / 10.0;
	case Property::RotateAxisX: return rstyle(style).rotate_axis_x;
	case Property::RotateAxisY: return rstyle(style).rotate_axis_y;
	case Property::RotateAxisZ: return rstyle(style).rotate_axis_z;
	case Property::ScaleX: return rstyle(style).scale_x;
	case Property::ScaleY: return rstyle(style).scale_y;
	case Property::ScaleZ: return rstyle(style).scale_z;
	case Property::RotatePresent: return rstyle(style).rotate_present;
	case Property::ScalePresent: return rstyle(style).scale_present;
	case Property::TranslatePresent: return rstyle(style).translate_present;
	case Property::TranslateX: return rstyle(style).translate_x;
	case Property::TranslateY: return rstyle(style).translate_y;
	case Property::TranslateZ: return rstyle(style).translate_z;
	case Property::TranslateXPercent: return rstyle(style).translate_x_percent;
	case Property::TranslateYPercent: return rstyle(style).translate_y_percent;
	case Property::TransformTranslateX: return rstyle(style).transform_translate_x;
	case Property::TransformTranslateY: return rstyle(style).transform_translate_y;
	case Property::TransformTranslateZ: return rstyle(style).transform_translate_z;
	case Property::TransformTranslateXPercent: return rstyle(style).transform_translate_x_percent;
	case Property::TransformTranslateYPercent: return rstyle(style).transform_translate_y_percent;
	case Property::TransformScaleX: return rstyle(style).transform_scale_x;
	case Property::TransformScaleY: return rstyle(style).transform_scale_y;
	case Property::TransformScaleZ: return rstyle(style).transform_scale_z;
#endif
	case Property::FilterBlur: return (GEA_CSS_FILTERS ? rstyle(style).filter_blur_radius : 0);
	case Property::Opacity: return style.opacity;
	case Property::Width: return style.width;
	case Property::Height: return style.height;
	case Property::WidthPercent: return style.width_percent == kUnset ? 0 : style.width_percent;
	case Property::HeightPercent: return style.height_percent == kUnset ? 0 : style.height_percent;
	case Property::LineHeight: return style.line_height;
	case Property::FontWeight: return style.font_weight;
	case Property::Top: return GEA_CSS_POSITION_PX_0(style) == kUnset ? 0 : GEA_CSS_POSITION_PX_0(style);
	case Property::Right: return GEA_CSS_POSITION_PX_1(style) == kUnset ? 0 : GEA_CSS_POSITION_PX_1(style);
	case Property::Bottom: return GEA_CSS_POSITION_PX_2(style) == kUnset ? 0 : GEA_CSS_POSITION_PX_2(style);
	case Property::Left: return GEA_CSS_POSITION_PX_3(style) == kUnset ? 0 : GEA_CSS_POSITION_PX_3(style);
	case Property::TopPercent: return GEA_CSS_POSITION_PERCENT_0(style) == kUnset ? 0 : GEA_CSS_POSITION_PERCENT_0(style);
	case Property::RightPercent: return GEA_CSS_POSITION_PERCENT_1(style) == kUnset ? 0 : GEA_CSS_POSITION_PERCENT_1(style);
	case Property::BottomPercent: return GEA_CSS_POSITION_PERCENT_2(style) == kUnset ? 0 : GEA_CSS_POSITION_PERCENT_2(style);
	case Property::LeftPercent: return GEA_CSS_POSITION_PERCENT_3(style) == kUnset ? 0 : GEA_CSS_POSITION_PERCENT_3(style);
	case Property::BackgroundColor: return style.bg_color;
	case Property::Color: return style.text_color;
	case Property::BorderRadiusTopLeft: return style.border_radius[GEA_CSS_RADIUS_INDEX(0)];
	case Property::BorderRadiusTopRight: return style.border_radius[GEA_CSS_RADIUS_INDEX(1)];
	case Property::BorderRadiusBottomRight: return style.border_radius[GEA_CSS_RADIUS_INDEX(2)];
	case Property::BorderRadiusBottomLeft: return style.border_radius[GEA_CSS_RADIUS_INDEX(3)];
	default: return 0;
	}
}

double currentStyleValue(const Node &node, Property property)
{
	return currentStyleValue(node.computedStyle(), property);
}

struct CssAnimationTrack {
	Property property;
	gea::css::KeyframeList keyframes;
};

struct CssAnimationTrackList {
	static constexpr std::size_t kInlineTrackCapacity = 8;

	CssAnimationTrack inlineTracks[kInlineTrackCapacity]{};
	CssAnimationTrack *spillTracks = nullptr;
	std::size_t spillCount = 0;
	std::size_t spillCapacity = 0;
	std::uint8_t inlineCount = 0;
	bool spilled = false;

	CssAnimationTrackList() = default;
	CssAnimationTrackList(const CssAnimationTrackList &) = delete;
	CssAnimationTrackList &operator=(const CssAnimationTrackList &) = delete;

	~CssAnimationTrackList()
	{
		delete[] spillTracks;
	}

	std::size_t size() const { return spilled ? spillCount : inlineCount; }
	bool empty() const { return size() == 0; }

	CssAnimationTrack &at(std::size_t index)
	{
		return spilled ? spillTracks[index] : inlineTracks[index];
	}

	const CssAnimationTrack &at(std::size_t index) const
	{
		return spilled ? spillTracks[index] : inlineTracks[index];
	}

	CssAnimationTrack &push(Property property)
	{
		if (!spilled && inlineCount < kInlineTrackCapacity) {
			CssAnimationTrack &track = inlineTracks[inlineCount++];
			track.property = property;
			track.keyframes.clear();
			return track;
		}
		if (!spilled) {
			spillCapacity = kInlineTrackCapacity * 2;
			spillTracks = new CssAnimationTrack[spillCapacity];
			for (std::size_t i = 0; i < inlineCount; ++i)
				spillTracks[i] = inlineTracks[i];
			spillCount = inlineCount;
			spilled = true;
		}
		if (spillCount >= spillCapacity) {
			const std::size_t nextCapacity = spillCapacity ? spillCapacity * 2 : kInlineTrackCapacity * 2;
			CssAnimationTrack *next = new CssAnimationTrack[nextCapacity];
			for (std::size_t i = 0; i < spillCount; ++i)
				next[i] = spillTracks[i];
			delete[] spillTracks;
			spillTracks = next;
			spillCapacity = nextCapacity;
		}
		CssAnimationTrack &track = spillTracks[spillCount++];
		track.property = property;
		track.keyframes.clear();
		return track;
	}

	void removeShortTracks()
	{
		std::size_t write = 0;
		const std::size_t n = size();
		for (std::size_t read = 0; read < n; ++read) {
			CssAnimationTrack &track = at(read);
			if (track.keyframes.size() < 2) continue;
			if (write != read) at(write) = track;
			++write;
		}
		if (spilled)
			spillCount = write;
		else
			inlineCount = static_cast<std::uint8_t>(write);
	}
};

void addTrackKeyframe(CssAnimationTrackList &tracks, Property property, double offset, double value)
{
	for (std::size_t i = 0, n = tracks.size(); i < n; ++i) {
		CssAnimationTrack &track = tracks.at(i);
		if (track.property != property) continue;
		track.keyframes.push_back({offset, value});
		return;
	}
	CssAnimationTrack &track = tracks.push(property);
	track.keyframes.push_back({offset, value});
}

void addTransformComponentKeyframes(CssAnimationTrackList &tracks, double offset, const TransformComponents &transform)
{
	if (transform.hasTranslateX || transform.hasTranslateY || transform.hasTranslateZ)
		addTrackKeyframe(tracks, Property::TransformTranslateOuterAxes, offset, transform.translateOuterAxes);
	if (transform.hasRotateX) addTrackKeyframe(tracks, Property::TransformRotateX, offset, transform.rotateX / 10.0);
	if (transform.hasRotateY) addTrackKeyframe(tracks, Property::TransformRotateY, offset, transform.rotateY / 10.0);
	if (transform.hasRotateZ) addTrackKeyframe(tracks, Property::TransformRotate, offset, transform.rotateZ / 10.0);
	if (transform.hasTranslateX) addTrackKeyframe(tracks, Property::TransformTranslateX, offset, transform.translateX);
	if (transform.hasTranslateY) addTrackKeyframe(tracks, Property::TransformTranslateY, offset, transform.translateY);
	if (transform.hasTranslateZ) addTrackKeyframe(tracks, Property::TransformTranslateZ, offset, transform.translateZ);
	if (transform.hasTranslateX) addTrackKeyframe(tracks, Property::TransformTranslateXPercent, offset, transform.translateXPercent);
	if (transform.hasTranslateY) addTrackKeyframe(tracks, Property::TransformTranslateYPercent, offset, transform.translateYPercent);
	if (transform.hasScaleX) addTrackKeyframe(tracks, Property::TransformScaleX, offset, transform.scaleX);
	if (transform.hasScaleY) addTrackKeyframe(tracks, Property::TransformScaleY, offset, transform.scaleY);
	if (transform.hasScaleZ) addTrackKeyframe(tracks, Property::TransformScaleZ, offset, transform.scaleZ);
}

void addTransformKeyframes(CssAnimationTrackList &tracks, int nodeId, int offsetPermille, const std::string &value)
{
	const TransformComponents transform = parseTransformComponents(value, nodeId);
	const double offset = std::max(0, std::min(1000, offsetPermille)) / 1000.0;
	addTransformComponentKeyframes(tracks, offset, transform);
}

bool addCompiledPropertyKeyframe(CssAnimationTrackList &tracks, int nodeId, int offsetPermille, const CssCompiledValue &compiled)
{
	const double offset = std::max(0, std::min(1000, offsetPermille)) / 1000.0;
	switch (compiled.kind) {
	case CssCompiledKind::Noop:
		return true;
	case CssCompiledKind::DirectProperty: {
		const Property property = static_cast<Property>(compiled.values[0]);
		switch (property) {
#if GEA_CSS_TRANSFORMS
		case Property::RotateAngle:
			addTrackKeyframe(tracks, property, offset, compiled.values[1] / 10.0); return true;
		case Property::RotatePresent:
		case Property::RotateAxisX:
		case Property::RotateAxisY:
		case Property::RotateAxisZ:
		case Property::ScalePresent:
		case Property::ScaleX:
		case Property::ScaleY:
		case Property::ScaleZ:
#endif
		case Property::Opacity:
		case Property::Width:
		case Property::Height:
		case Property::Left:
		case Property::Top:
		case Property::BackgroundColor:
		case Property::Color:
		case Property::FilterBlur:
			addTrackKeyframe(tracks, property, offset, compiled.values[1]);
			return true;
		default:
			return false;
		}
	}
	case CssCompiledKind::Opacity:
		addTrackKeyframe(tracks, Property::Opacity, offset, compiled.values[0]);
		return true;
	case CssCompiledKind::Color:
		if (compiled.declaration == CssDeclarationId::Background || compiled.declaration == CssDeclarationId::BackgroundColor) {
			addTrackKeyframe(tracks, Property::BackgroundColor, offset, compiled.values[0]);
			return true;
		}
		if (compiled.declaration == CssDeclarationId::Color) {
			addTrackKeyframe(tracks, Property::Color, offset, compiled.values[0]);
			return true;
		}
		return false;
	case CssCompiledKind::ColorVar: {
		ResolvedCompiledCssColor color;
		const bool hasFallback = compiled.aux != 0;
		if (!resolveCompiledColorRef(nodeId,
		                             static_cast<CssAtomId>(compiled.values[0]),
		                             hasFallback ? 1 : 0,
		                             compiled.values[1],
		                             static_cast<style_color_t>(compiled.values[2]),
		                             static_cast<std::uint8_t>(hasFallback ? compiled.values[3] : 0),
		                             color))
			return false;
		if (compiled.declaration == CssDeclarationId::Background || compiled.declaration == CssDeclarationId::BackgroundColor) {
			addTrackKeyframe(tracks, Property::BackgroundColor, offset, color.styleColor);
			return true;
		}
		if (compiled.declaration == CssDeclarationId::Color) {
			addTrackKeyframe(tracks, Property::Color, offset, color.styleColor);
			return true;
		}
		return false;
	}
	case CssCompiledKind::Length:
	case CssCompiledKind::Size:
	case CssCompiledKind::PositionOffset: {
		const CssLengthSpec &length = compiled.lengths[0];
		if (compiled.declaration == CssDeclarationId::Width) {
			addTrackKeyframe(tracks, Property::Width, offset, resolveCompiledLengthForNode(length, nodeId, LengthAxis::Horizontal));
			return true;
		}
		if (compiled.declaration == CssDeclarationId::Height) {
			addTrackKeyframe(tracks, Property::Height, offset, resolveCompiledLengthForNode(length, nodeId, LengthAxis::Vertical));
			return true;
		}
		if (compiled.declaration == CssDeclarationId::Left) {
			addTrackKeyframe(tracks, Property::Left, offset, resolveCompiledLengthForNode(length, nodeId, LengthAxis::Horizontal));
			return true;
		}
		if (compiled.declaration == CssDeclarationId::Top) {
			addTrackKeyframe(tracks, Property::Top, offset, resolveCompiledLengthForNode(length, nodeId, LengthAxis::Vertical));
			return true;
		}
		return false;
	}
	case CssCompiledKind::Transform:
		if (compiled.declaration == CssDeclarationId::Translate) {
			const auto t = transformFromCompiled(compiled, nodeId);
			addTrackKeyframe(tracks, Property::TranslatePresent, offset, t.hasTranslateX || t.hasTranslateY || t.hasTranslateZ);
			addTrackKeyframe(tracks, Property::TranslateX, offset, t.translateX);
			addTrackKeyframe(tracks, Property::TranslateY, offset, t.translateY);
			addTrackKeyframe(tracks, Property::TranslateZ, offset, t.translateZ);
			addTrackKeyframe(tracks, Property::TranslateXPercent, offset, t.translateXPercent);
			addTrackKeyframe(tracks, Property::TranslateYPercent, offset, t.translateYPercent);
			return true;
		}
		addTransformComponentKeyframes(tracks, offset, transformFromCompiled(compiled, nodeId));
		return true;
	case CssCompiledKind::Rotate:
		if (compiled.declaration != CssDeclarationId::Rotate) return false;
		addTrackKeyframe(tracks, Property::RotatePresent, offset, compiled.aux);
		addTrackKeyframe(tracks, Property::RotateAngle, offset, compiled.values[0] / 10.0);
		addTrackKeyframe(tracks, Property::RotateAxisX, offset, compiled.values[1]);
		addTrackKeyframe(tracks, Property::RotateAxisY, offset, compiled.values[2]);
		addTrackKeyframe(tracks, Property::RotateAxisZ, offset, compiled.values[3]);
		return true;
	case CssCompiledKind::Scale:
		if (compiled.declaration != CssDeclarationId::Scale) return false;
		addTrackKeyframe(tracks, Property::ScalePresent, offset, compiled.aux);
		addTrackKeyframe(tracks, Property::ScaleX, offset, compiled.values[0]);
		addTrackKeyframe(tracks, Property::ScaleY, offset, compiled.values[1]);
		addTrackKeyframe(tracks, Property::ScaleZ, offset, compiled.values[2]);
		return true;
	case CssCompiledKind::FilterBlur: {
		int radius = compiled.aux == 0 ? 0 : resolveCompiledLengthForNode(compiled.lengths[0], nodeId, LengthAxis::None);
		if (radius < 0) radius = 0;
		if (radius > 64) radius = 64;
		addTrackKeyframe(tracks, Property::FilterBlur, offset, radius);
		return true;
	}
	default:
		return false;
	}
}

void addPropertyKeyframe(CssAnimationTrackList &tracks, int nodeId, int offsetPermille, CssDeclarationId declaration, const std::string &value)
{
	const double offset = std::max(0, std::min(1000, offsetPermille)) / 1000.0;
	if (declaration == CssDeclarationId::Translate) {
		std::string function;
		if (!individualTranslateFunction(value, function)) return;
		const auto t = parseTransformComponents(function, nodeId);
		addTrackKeyframe(tracks, Property::TranslatePresent, offset, t.hasTranslateX || t.hasTranslateY || t.hasTranslateZ);
		addTrackKeyframe(tracks, Property::TranslateX, offset, t.translateX);
		addTrackKeyframe(tracks, Property::TranslateY, offset, t.translateY);
		addTrackKeyframe(tracks, Property::TranslateZ, offset, t.translateZ);
		addTrackKeyframe(tracks, Property::TranslateXPercent, offset, t.translateXPercent);
		addTrackKeyframe(tracks, Property::TranslateYPercent, offset, t.translateYPercent);
		return;
	}
	if (declaration == CssDeclarationId::Transform) {
		addTransformKeyframes(tracks, nodeId, offsetPermille, value);
		return;
	}
	if (declaration == CssDeclarationId::Opacity) addTrackKeyframe(tracks, Property::Opacity, offset, parseOpacity(value));
	else if (declaration == CssDeclarationId::Rotate) {
		IndividualRotation r;
		if (!parseIndividualRotation(value, r)) return;
		addTrackKeyframe(tracks, Property::RotatePresent, offset, toLowerAscii(trimCssValue(value)) != "none");
		addTrackKeyframe(tracks, Property::RotateAngle, offset, r.angle / 10.0);
		addTrackKeyframe(tracks, Property::RotateAxisX, offset, r.x);
		addTrackKeyframe(tracks, Property::RotateAxisY, offset, r.y);
		addTrackKeyframe(tracks, Property::RotateAxisZ, offset, r.z);
	}
	else if (declaration == CssDeclarationId::Scale) {
		int scale[3]; if (!parseIndividualScale(value, scale)) return;
		addTrackKeyframe(tracks, Property::ScalePresent, offset, toLowerAscii(trimCssValue(value)) != "none");
		addTrackKeyframe(tracks, Property::ScaleX, offset, scale[0]);
		addTrackKeyframe(tracks, Property::ScaleY, offset, scale[1]);
		addTrackKeyframe(tracks, Property::ScaleZ, offset, scale[2]);
	}
	else if (declaration == CssDeclarationId::Width) addTrackKeyframe(tracks, Property::Width, offset, parseLengthForNode(value, nodeId, LengthAxis::Horizontal));
	else if (declaration == CssDeclarationId::Height) addTrackKeyframe(tracks, Property::Height, offset, parseLengthForNode(value, nodeId, LengthAxis::Vertical));
	else if (declaration == CssDeclarationId::Left) addTrackKeyframe(tracks, Property::Left, offset, parseLengthForNode(value, nodeId, LengthAxis::Horizontal));
	else if (declaration == CssDeclarationId::Top) addTrackKeyframe(tracks, Property::Top, offset, parseLengthForNode(value, nodeId, LengthAxis::Vertical));
	else if (declaration == CssDeclarationId::Background || declaration == CssDeclarationId::BackgroundColor)
		addTrackKeyframe(tracks, Property::BackgroundColor, offset, parseColorStyleValue(value));
	else if (declaration == CssDeclarationId::Color)
		addTrackKeyframe(tracks, Property::Color, offset, parseColorStyleValue(value));
	else if (declaration == CssDeclarationId::Filter)
		addTrackKeyframe(tracks, Property::FilterBlur, offset, parseFilterBlurRadius(value, nodeId));
}

void sortTrackKeyframesByOffset(gea::css::KeyframeList &keyframes)
{
	for (std::size_t i = 1; i < keyframes.size(); ++i) {
		const gea::css::Keyframe keyframe = keyframes[i];
		std::size_t j = i;
		while (j > 0 && keyframe.offset < keyframes[j - 1].offset) {
			keyframes[j] = keyframes[j - 1];
			--j;
		}
		keyframes[j] = keyframe;
	}
}

void normalizeTrackEndpoints(CssAnimationTrack &track, const Node &node)
{
	sortTrackKeyframesByOffset(track.keyframes);
	if (track.keyframes.empty()) return;
	const double current = currentStyleValue(node, track.property);
	const bool needsStart = track.keyframes.front().offset > 0.0;
	const bool needsEnd = track.keyframes.back().offset < 1.0;
	if (needsStart) track.keyframes.push_back({0.0, current});
	if (needsEnd) track.keyframes.push_back({1.0, current});
	if (needsStart) sortTrackKeyframesByOffset(track.keyframes);
}

void buildAnimationTracksForNode(int nodeId, const CssAnimationSpec &spec, CssAnimationTrackList &tracks)
{
	if (!spec.valid) return;
	auto &state = treeState();
	if (nodeId < 0 || nodeId >= state.nodeCount) return;

	const DenseRuleBucketSpan indices = keyframeRuleIndicesForName(spec.nameAtom);
	if (indices.empty()) return;
	const auto &rules = keyframeRules();
	for (std::size_t i = 0; i < indices.count; ++i) {
		const int ri = indices.data[i];
		if (ri < 0 || ri >= static_cast<int>(rules.size())) continue;
		const auto &rule = rules[ri];
		if (const CssCompiledValue *compiled = compiledCssValueForHandle(rule.compiledValue)) {
			if (addCompiledPropertyKeyframe(tracks, nodeId, rule.offsetPermille, *compiled)) continue;
		}
		addPropertyKeyframe(tracks,
		                    nodeId,
		                    rule.offsetPermille,
		                    rule.declaration,
		                    cssRuleTextForHandle(rule.valueText).str());
	}
	for (std::size_t i = 0, n = tracks.size(); i < n; ++i) {
		auto &track = tracks.at(i);
		normalizeTrackEndpoints(track, state.nodes[nodeId]);
		if (track.property == Property::TranslatePresent || track.property == Property::RotatePresent || track.property == Property::ScalePresent) {
			// `none` interpolates as identity whenever another endpoint has a
			// translation. The entire active interval then establishes a context.
			bool present = false;
			for (std::size_t k = 0; k < track.keyframes.size(); ++k) present |= track.keyframes[k].value != 0;
			if (present) for (std::size_t k = 0; k < track.keyframes.size(); ++k) track.keyframes[k].value = 1;
		}
	}
	tracks.removeShortTracks();
}

bool isRotationAxisTrack(Property property)
{
	return property == Property::RotateAxisX || property == Property::RotateAxisY || property == Property::RotateAxisZ;
}

gea::css::Animation animationFromTrack(int nodeId, const CssAnimationSpec &spec, const CssAnimationTrack &track, const CssAnimationTrackList &tracks)
{
	gea::css::Animation animation;
	animation.nodeId = nodeId;
	animation.property = track.property;
	animation.kind = gea::css::kindOf(track.property);
	animation.keyframes = track.keyframes;
	if (track.property == Property::RotateAngle) {
		for (std::size_t k = 0; k < track.keyframes.size(); ++k) {
			gea::css::RotationAxis axis;
			for (std::size_t i = 0; i < tracks.size(); ++i) {
				const auto &component = tracks.at(i);
				if (!isRotationAxisTrack(component.property)) continue;
				for (std::size_t j = 0; j < component.keyframes.size(); ++j) {
					if (component.keyframes[j].offset != track.keyframes[k].offset) continue;
					const double value = component.keyframes[j].value / 1000000.0;
					if (component.property == Property::RotateAxisX) axis.x = value;
					else if (component.property == Property::RotateAxisY) axis.y = value;
					else axis.z = value;
				}
			}
			animation.rotationAxes.push_back(axis);
		}
	}
	animation.easing = spec.easing;
	animation.durationMs = spec.durationMs;
	animation.delayMs = spec.delayMs;
	animation.iterations = spec.iterations;
	animation.direction = spec.direction;
	animation.fill = spec.fill;
	return animation;
}

void applyPrimedAnimationValue(const gea::css::Animation &animation, double value)
{
	NodeHandle node(animation.nodeId);
	if (!node) return;
	switch (animation.kind) {
	case gea::css::ValueKind::Angle:
		setStyleValue(node, animation.property, static_cast<int>(std::llround(value * 10.0)), StyleApplicationSource::ClassRule);
		return;
	case gea::css::ValueKind::Color: {
		const int rgb565 = static_cast<int>(std::llround(value));
		setStyleValue(node, animation.property, rgb565, StyleApplicationSource::ClassRule);
		if (animation.property == Property::BackgroundColor)
			setStyleValue(node, Property::HasBackground, 1, StyleApplicationSource::ClassRule);
		else if (animation.property == Property::ActiveBackgroundColor)
			setStyleValue(node, Property::HasActiveBackground, 1, StyleApplicationSource::ClassRule);
		return;
	}
	case gea::css::ValueKind::Scalar:
		setStyleValue(node, animation.property, static_cast<int>(std::llround(value)), StyleApplicationSource::ClassRule);
		return;
	}
}

// Motion declarations keep their authored text and their cascade order in a
// separate active bucket: they are timing metadata, not paint properties.
std::string motionDeclaration(const ActiveRulePlan &plan, CssDeclarationId declaration)
{
	std::string value;
	const auto &list = rules();
	auto visit = [&](int index) {
		const auto &rule = list[index];
		if (rule.declaration == declaration) value = cssRuleTextForHandle(rule.valueText).str();
	};
	if (plan.cachedEntry) {
		const auto bucket = activeRulePlanCachedRuleSpan(plan, kActiveMotion);
		for (std::size_t i = 0; i < bucket.count; ++i) visit(bucket.data[i].ruleIndex);
	} else {
		const auto bucket = activeRulePlanBucketSpan(plan, kActiveMotion);
		for (std::size_t i = 0; i < bucket.count; ++i) visit(bucket.data[i]);
	}
	return value;
}

struct NodeCssTransition {
	int node;
	Property property;
	double target;
	int handle = 0;
	std::uint32_t duration = 0, delay = 0;
	gea::css::Easing easing = gea::css::Easing::ease();
};
std::vector<NodeCssTransition> &nodeCssTransitions()
{
	static std::vector<NodeCssTransition> transitions;
	return transitions;
}

bool inlineTransitionBefore(int node, Property property, double &before)
{
	if (node < 0 || node >= treeState().nodeCount) return false;
	// Initial JSX props establish the first rendered frame, without animating
	// out of the element's uninitialized/default geometry.
	if (treeState().nodes[node].layout.width <= 0) return false;
	for (const auto &entry : nodeCssTransitions()) {
		if (entry.node != node || entry.property != property || entry.duration == 0) continue;
		before = currentStyleValue(treeState().nodes[node], property);
		return true;
	}
	return false;
}

void applyInlineTransition(int node, Property property, double before)
{
	for (auto &entry : nodeCssTransitions()) {
		if (entry.node != node || entry.property != property) continue;
		const double target = currentStyleValue(treeState().nodes[node], property);
		if (target == entry.target && gea::css::AnimationEngine::instance().contains(entry.handle)) {
			applyPrimedAnimationValue(gea::css::Animation::transition(node, property, before, target, entry.duration), before);
			return;
		}
		gea::css::AnimationEngine::instance().cancel(entry.handle);
		entry.handle = 0;
		entry.target = target;
		if (target == before || target == kUnset || before == kUnset) return;
		auto animation = gea::css::Animation::transition(node, property, before, target, entry.duration, entry.easing, entry.delay);
		animation.fill = gea::css::Fill::Both;
		applyPrimedAnimationValue(animation, before);
		entry.handle = gea::css::AnimationEngine::instance().start(std::move(animation), g_cssAnimationNowMs);
		return;
	}
}

void clearNodeCssTransitions(int node)
{
	auto &entries = nodeCssTransitions();
	entries.erase(std::remove_if(entries.begin(), entries.end(), [&](const NodeCssTransition &entry) {
		if (entry.node != node) return false;
		gea::css::AnimationEngine::instance().cancel(entry.handle);
		return true;
	}), entries.end());
}

void primeCssTransitionsForNode(int node, const ComputedStyle &before, const ActiveRulePlan &plan)
{
	const std::string declaration = motionDeclaration(plan, CssDeclarationId::Transition);
	if (declaration.empty() || declaration == "none" || isDisplayNone(treeState().nodes[node].computedStyle())) {
		clearNodeCssTransitions(node);
		return;
	}
	struct Timing { Property property; std::uint32_t duration, delay; gea::css::Easing easing; };
	std::vector<Timing> timings;
	const Property supported[] = {Property::Width, Property::Height, Property::Left, Property::Top,
		Property::Opacity, Property::BackgroundColor, Property::Color,
		Property::BorderRadiusTopLeft, Property::BorderRadiusTopRight,
		Property::BorderRadiusBottomRight, Property::BorderRadiusBottomLeft,
		Property::TransformRotate, Property::TransformRotateX, Property::TransformRotateY,
		Property::TransformTranslateX, Property::TransformTranslateY, Property::TransformTranslateZ,
		Property::TransformScaleX, Property::TransformScaleY, Property::TransformScaleZ};
	for (const auto &item : splitTopLevel(declaration, ',')) {
		std::string name = "all";
		std::uint32_t duration = 0, delay = 0;
		bool sawDuration = false;
		auto easing = gea::css::Easing::ease();
		for (const auto &token : splitCssTokens(item)) {
			std::uint32_t ms;
			if (parseTimeMs(token, ms)) {
				if (!sawDuration) { duration = ms; sawDuration = true; } else delay = ms;
			} else if (token == "linear" || token == "ease" || token == "ease-in" || token == "ease-out" ||
			           token == "ease-in-out" || startsWith(token, "cubic-bezier(") || startsWith(token, "steps(")) easing = easingFromCss(token);
			else name = token;
		}
		for (Property property : supported) {
			bool matches = name == "all";
			if (name == "width") matches = property == Property::Width;
			else if (name == "height") matches = property == Property::Height;
			else if (name == "left") matches = property == Property::Left;
			else if (name == "top") matches = property == Property::Top;
			else if (name == "opacity") matches = property == Property::Opacity;
			else if (name == "background-color") matches = property == Property::BackgroundColor;
			else if (name == "color") matches = property == Property::Color;
			else if (name == "border-radius") matches = property >= Property::BorderRadiusTopLeft && property <= Property::BorderRadiusBottomLeft;
			else if (name == "transform") matches = property >= Property::TransformRotate && property <= Property::TransformScaleZ;
			if (!matches) continue;
			timings.erase(std::remove_if(timings.begin(), timings.end(), [&](const Timing &timing) { return timing.property == property; }), timings.end());
			timings.push_back({property, duration, delay, easing});
		}
	}
	auto &entries = nodeCssTransitions();
	entries.erase(std::remove_if(entries.begin(), entries.end(), [&](const NodeCssTransition &entry) {
		if (entry.node != node) return false;
		for (const auto &timing : timings) if (entry.property == timing.property) return false;
		gea::css::AnimationEngine::instance().cancel(entry.handle);
		return true;
	}), entries.end());
	for (const auto &timing : timings) {
		const double target = currentStyleValue(treeState().nodes[node], timing.property);
		auto it = std::find_if(entries.begin(), entries.end(), [&](const NodeCssTransition &entry) {
			return entry.node == node && entry.property == timing.property;
		});
		// The first computed style is a baseline, never an entrance transition.
		if (it == entries.end()) { entries.push_back({node, timing.property, target, 0, timing.duration, timing.delay, timing.easing}); continue; }
		it->duration = timing.duration; it->delay = timing.delay; it->easing = timing.easing;
		const double from = currentStyleValue(before, timing.property);
		if (it->target == target && timing.duration > 0 && gea::css::AnimationEngine::instance().contains(it->handle)) {
			applyPrimedAnimationValue(gea::css::Animation::transition(node, timing.property, from, target, timing.duration), from);
			continue;
		}
		gea::css::AnimationEngine::instance().cancel(it->handle);
		it->handle = 0;
		it->target = target;
		if (from == target || timing.duration == 0 || target == kUnset || from == kUnset) continue;
		auto animation = gea::css::Animation::transition(node, timing.property, from, target, timing.duration, timing.easing, timing.delay);
		animation.fill = gea::css::Fill::Both;
		applyPrimedAnimationValue(animation, from);
		it->handle = gea::css::AnimationEngine::instance().start(std::move(animation), g_cssAnimationNowMs);
	}
}

void primeCssAnimationsForNode(int node, const ActiveRulePlan *activePlan)
{
	const CssAnimationSpec spec = activePlan ? animationSpecForNodeFromActivePlan(*activePlan) : animationSpecForNode(node);
	if (!spec.valid || isDisplayNone(treeState().nodes[node].computedStyle())) {
		cancelNodeCssAnimation(node);
		return;
	}
	auto &animations = nodeCssAnimations();
	auto it = std::find_if(animations.begin(), animations.end(), [&](const NodeCssAnimation &entry) {
		return entry.node == node;
	});
	if (it != animations.end() && !sameAnimationSpec(it->spec, spec)) {
		cancelNodeCssAnimation(node);
		it = animations.end();
	}
	if (it == animations.end()) {
		animations.push_back({node, spec});
		it = animations.end() - 1;
	}
	const bool paused = activePlan && trimCssValue(motionDeclaration(*activePlan, CssDeclarationId::AnimationPlayState)) == "paused";
	if (it->paused != paused) {
		if (paused) it->pauseMs = g_cssAnimationNowMs;
		else it->startMs += g_cssAnimationNowMs - it->pauseMs;
		it->paused = paused;
		for (int handle : it->handles) gea::css::AnimationEngine::instance().setPaused(handle, paused, g_cssAnimationNowMs);
	}
	const double elapsed = it->started
	    ? static_cast<double>(static_cast<std::int32_t>((it->paused ? it->pauseMs : g_cssAnimationNowMs) - it->startMs)) : 0.0;
	CssAnimationTrackList tracks;
	buildAnimationTracksForNode(node, spec, tracks);
	for (std::size_t i = 0, n = tracks.size(); i < n; ++i) {
		const CssAnimationTrack &track = tracks.at(i);
		if (isRotationAxisTrack(track.property)) continue;
		const gea::css::Animation animation = animationFromTrack(node, spec, track, tracks);
		const gea::css::Progress progress = gea::css::computeProgress(animation, elapsed);
		if (!progress.active) continue;
		if (!animation.rotationAxes.empty())
			gea::css::applyRotationSample(animation, progress.p, [&](Property property, int value) {
				setStyleValue(NodeHandle(node), property, value, StyleApplicationSource::ClassRule);
			});
		else applyPrimedAnimationValue(animation, gea::css::sampleTrack(animation, progress.p));
	}
}

void startAnimationForNode(NodeCssAnimation &entry, std::uint32_t nowMs)
{
	CssAnimationTrackList tracks;
	buildAnimationTracksForNode(entry.node, entry.spec, tracks);
	entry.startMs = nowMs;
	entry.started = true;
	if (entry.paused) entry.pauseMs = nowMs;
	for (std::size_t i = 0, n = tracks.size(); i < n; ++i) {
		const CssAnimationTrack &track = tracks.at(i);
		if (isRotationAxisTrack(track.property)) continue;
		gea::css::Animation animation = animationFromTrack(entry.node, entry.spec, track, tracks);
		entry.handles.push_back(gea::css::AnimationEngine::instance().start(std::move(animation), nowMs));
		if (entry.paused) gea::css::AnimationEngine::instance().setPaused(entry.handles.back(), true, nowMs);
	}
}

#endif

}  // namespace

bool MediaQueryMatch::matches() const
{
	return mediaConditionMatches(query, true);
}

bool StyleValues::hasTextBackgroundClip(const ComputedStyle &style)
{
	const auto handle = rstyle(style).bg_clip;
	const auto &lists = backgroundClipLists();
	if (!handle || handle > lists.size()) return false;
	const auto &list = lists[handle - 1];
	return std::any_of(list.begin(), list.end(), [](std::uint8_t clip) { return clip == 3 || clip == 5; });
}

#if GEA_CSS_BORDER_IMAGE
const BorderImageSource *StyleValues::borderImageSource(const ComputedStyle &style)
{
	const auto handle = rstyle(style).border_image_source;
	const auto &list = borderImageSources();
	return handle && handle <= list.size() ? &list[handle - 1] : nullptr;
}

BorderImageSides StyleValues::borderImageSides(const ComputedStyle &style, int which)
{
	const auto &r = rstyle(style);
	const auto handle = which == 0 ? r.border_image_slice : which == 1 ? r.border_image_width : r.border_image_outset;
	const auto &list = borderImageSideLists();
	return handle && handle <= list.size() ? list[handle - 1] : initialBorderImageSides(which);
}

int StyleValues::borderImageOutsetExtent(const ComputedStyle &style)
{
	if (!rstyle(style).border_image_source) return 0;
	const auto outset = borderImageSides(style, 2);
	float extent = 0.0f;
	for (int i = 0; i < 4; ++i)
		extent = std::max(extent, outset.kind[i] == 1 ? outset.value[i] : outset.value[i] * computedBorderWidth(style, i));
	return static_cast<int>(std::ceil(extent));
}
#endif

#if GEA_CSS_BACKGROUND_BLEND
int StyleValues::backgroundBlendMode(const ComputedStyle &style, int layer)
{
	const auto handle = rstyle(style).bg_blend;
	const auto &lists = backgroundBlendLists();
	if (!handle || handle > lists.size()) return 0;
	const auto &list = lists[handle - 1];
	return list[std::max(0, layer) % list.size()];
}
#endif

int StyleValues::backgroundClip(const ComputedStyle &style, int layer)
{
	const auto handle = rstyle(style).bg_clip;
	const auto &lists = backgroundClipLists();
	int clip = 0;
	if (handle && handle <= lists.size()) {
		const auto &list = lists[handle - 1];
		clip = list[std::max(0, layer) % list.size()];
	}
	// A local background scrolls with a scroll container's contents, so its
	// painting area is the scrollport: border-box clipping acts as padding-box.
	if (clip != 0 || !overflowEstablishesContext(style)) return clip;
	const int attachments = rstyle(style).bg_attachment_list;
	const auto &placements = backgroundPlacementLists();
	if (attachments < 0 || attachments >= static_cast<int>(placements.size()) || placements[attachments].empty()) return clip;
	const auto &list = placements[attachments];
	return list[std::max(0, layer) % list.size()].a == 2 ? 1 : clip;
}

BackgroundPlacement StyleValues::backgroundPlacement(const ComputedStyle &style, int nodeId, int layer,
                                                     int x, int y, int width, int height,
                                                     int intrinsicWidth, int intrinsicHeight)
{
	const auto &r = rstyle(style);
	auto entry = [&](int handle) -> const CssBackgroundPair * {
		const auto &lists = backgroundPlacementLists();
		if (handle < 0 || handle >= static_cast<int>(lists.size()) || lists[handle].empty()) return nullptr;
		return &lists[handle][std::max(0, layer) % lists[handle].size()];
	};
	BackgroundPlacement out{x, y, width, height};
	if (const auto *v = entry(r.bg_attachment_list)) out.attachment = v->a;
	if (const auto *v = entry(r.bg_origin_list)) out.origin = v->a;
	if (const auto *v = entry(r.bg_repeat_list)) { out.repeatX = v->a; out.repeatY = v->b; }
	// nodeId comes from ViewGeometry::nodeIndex(), which is -1 for a box that is
	// not a slot of the tree (a Node recorded straight from the stack, as the
	// renderer tests do). Indexing nodes[-1] read whatever sits before the heap
	// TreeState and handed its garbage rare_style handle to rstyle(), so the
	// result -- and whether the process segfaulted -- depended on the address
	// layout. Such a box has no scroll state, and its own style is the only
	// border/padding there is to inset by.
	const auto &state = treeState();
	const Node *node = nodeId >= 0 && nodeId < state.nodeCount ? &state.nodes[nodeId] : nullptr;
	const ComputedStyle &box = node ? node->computedStyle() : style;
	if (out.attachment == 1) {
		x = y = 0; width = state.mountedWidth; height = state.mountedHeight;
	} else {
		if (out.attachment == 2 && node) {
			width = std::max<int>(width, node->layout.scroll_content_width);
			height = std::max<int>(height, node->layout.scroll_content_height);
			x -= node->layout.scroll_x; y -= node->layout.scroll_y;
		}
		if (out.origin != 0) {
			int inset[4];
			for (int i = 0; i < 4; ++i) inset[i] = computedBorderWidth(box, i) +
			    (out.origin == 2 ? std::max<int>(0, box.padding[i]) : 0);
			x += inset[3]; y += inset[0]; width -= inset[1]+inset[3]; height -= inset[0]+inset[2];
		}
	}
	width = std::max(0, width); height = std::max(0, height);
	out.areaX = x; out.areaY = y; out.areaWidth = width; out.areaHeight = height;
	auto length = [&](const CssLengthSpec &spec, int basis, int automatic) {
		const auto value = resolveCompiledLengthForNodeDetailed(spec, nodeId, LengthAxis::None);
		return value.isAuto ? automatic : roundToInt(value.isPercent ? value.value*basis/1000.0 : value.value);
	};
	out.width = width; out.height = height;
	const bool image = intrinsicWidth > 0 && intrinsicHeight > 0;
	if (image) { out.width = intrinsicWidth; out.height = intrinsicHeight; }
	if (const auto *v = entry(r.bg_size_list)) {
		if (!image) {
			out.width = std::max(0, length(v->x, width, width));
			out.height = std::max(0, length(v->y, height, height));
		} else if (v->a) {
			// contain fits the image in the area, cover fills the area with it.
			const double scaleX = static_cast<double>(width) / intrinsicWidth, scaleY = static_cast<double>(height) / intrinsicHeight;
			const double scale = v->a == 1 ? std::min(scaleX, scaleY) : std::max(scaleX, scaleY);
			out.width = std::max(1, roundToInt(intrinsicWidth * scale));
			out.height = std::max(1, roundToInt(intrinsicHeight * scale));
		} else {
			// An auto side follows the other through the image's ratio, or is intrinsic.
			const int w = length(v->x, width, -1), h = length(v->y, height, -1);
			if (w >= 0) out.width = w;
			if (h >= 0) out.height = h;
			if (w >= 0 && h < 0) out.height = roundToInt(static_cast<double>(w) * intrinsicHeight / intrinsicWidth);
			if (h >= 0 && w < 0) out.width = roundToInt(static_cast<double>(h) * intrinsicWidth / intrinsicHeight);
		}
	}
	if (out.repeatX == 2 && out.width > 0) out.width = std::max(1, width / std::max(1, roundToInt(static_cast<double>(width)/out.width)));
	if (out.repeatY == 2 && out.height > 0) out.height = std::max(1, height / std::max(1, roundToInt(static_cast<double>(height)/out.height)));
	out.x = x; out.y = y;
	if (const auto *v = entry(r.bg_position_list)) {
		out.x += length(v->x, width-out.width, 0);
		out.y += length(v->y, height-out.height, 0);
	}
	return out;
}

bool StyleValues::applyBackgroundImage(ComputedStyle &style, int handle, int nodeId)
{
	return applyBackgroundImageToStyle(style, handle, nodeId);
}

#if GEA_CSS_BACKGROUND_IMAGES
const StyleValues::BackgroundImageLayer *StyleValues::backgroundImageLayers(const ComputedStyle &style, int &count)
{
	const auto &lists = backgroundImageLists();
	const int handle = rstyle(style).bg_image_list;
	count = 0;
	if (handle < 0 || handle >= static_cast<int>(lists.size())) return nullptr;
	count = static_cast<int>(lists[handle].size());
	return lists[handle].data();
}
#endif


void beginStyleMountBatch()
{
	g_styleMountBatchActive = true;
}

bool styleMountBatchActive()
{
	return g_styleMountBatchActive;
}

void endStyleMountBatch()
{
	if (!g_styleMountBatchActive) return;
	g_styleMountBatchActive = false;
	if (g_pendingRecomputeRoots.empty()) {
		g_forceFullSubtreeMark.clear();
		return;
	}

	g_pendingRecomputeMark.clear();
	std::vector<int> roots;
	auto &state = treeState();
	roots.reserve(g_pendingRecomputeRoots.size());
	for (const int node : g_pendingRecomputeRoots) {
		if (node < 0 || node >= state.nodeCount) continue;
		if (g_pendingRecomputeMark.contains(node)) continue;
		g_pendingRecomputeMark.insert(node);
		roots.push_back(node);
	}
	g_pendingRecomputeRoots.clear();
	if (roots.empty()) {
		g_forceFullSubtreeMark.clear();
		return;
	}

#if GEA_RECPROF
	g_profResetUs = g_profCandUs = g_profApplyUs = g_profVarUs = g_profMiscUs = g_profPseudoUs = g_profBodyUs = 0;
	g_profBgUs = g_profXformUs = g_profLenUs = g_profColorUs = 0;
	g_profNodes = g_profApplyCalls = g_profBgCalls = g_profXformCalls = g_profLenCalls = g_profColorCalls = 0;
	const int64_t _batchStart = recNow();
#endif
	// The top-most pending roots: a root whose ancestor is also pending is covered by
	// that ancestor's subtree recompute (and for a mount where every node is pending,
	// recomputing each separately would reintroduce the O(nodes^2) blow-up).
	std::vector<int> topRoots;
	topRoots.reserve(roots.size());
	for (const int node : roots) {
		if (node < 0 || node >= state.nodeCount) continue;
		bool covered = false;
		for (int ancestor = state.nodes[node].parent; ancestor >= 0; ancestor = state.nodes[ancestor].parent) {
			if (g_pendingRecomputeMark.contains(ancestor)) {
				covered = true;
				break;
			}
		}
		if (!covered) topRoots.push_back(node);
	}

	// `:root` matches the tree root, and mount() hangs the app under a tagless,
	// classless wrapper that no class change ever queues. Left unstyled, its
	// `:root { --x: ... }` declarations never land, every var() below it falls
	// back to nothing (no backgrounds, default text colour), and repaints then
	// draw over stale pixels. Style each pending subtree's tree root first so
	// its custom properties exist before descendants resolve them.
	std::vector<int> styledTreeRoots;
	for (const int node : topRoots) {
		int treeRoot = node;
		while (state.nodes[treeRoot].parent >= 0) treeRoot = state.nodes[treeRoot].parent;
		if (treeRoot == node || g_pendingRecomputeMark.contains(treeRoot)) continue;
		if (std::find(styledTreeRoots.begin(), styledTreeRoots.end(), treeRoot) != styledTreeRoots.end()) continue;
		styledTreeRoots.push_back(treeRoot);
		recomputeNodeClassStyles(treeRoot);
	}

	// Incremental recompute: a near-root class change (e.g. a theme switch) only
	// re-styles nodes that actually depend on what changed; the rest keep their
	// already-correct computed style. Equivalent to recomputeSubtreeClassStyles but
	// skips the per-node parse/dispatch cost for unaffected nodes.
#if GEA_INCREMENTAL_VERIFY
	g_incrRecomputedNodes.clear();
#endif
	for (const int node : topRoots) recomputeSubtreeIncremental(node, g_pendingRecomputeMark);

#if GEA_INCREMENTAL_VERIFY
	// Prove equivalence on-device: snapshot the incremental result, then run the full
	// recompute and assert every node's computed style is byte-identical.
	std::vector<int> vIds;
	std::vector<ComputedStyle> vStyles;
	std::vector<int> vImg;
	for (const int node : topRoots) collectSubtreeStyles(node, vIds, vStyles, vImg);
	for (const int node : topRoots) recomputeSubtreeClassStyles(node);
	int mismatches = 0;
	int logged = 0;
	for (std::size_t i = 0; i < vIds.size(); ++i) {
		const int id = vIds[i];
		// Field-wise compare (ComputedStyle has padding, so memcmp gives false diffs).
		// styleEqualExceptTextPaint covers every field but text_color, which we add.
		const bool equal = styleEqualExceptTextPaint(vStyles[i], state.nodes[id].computedStyle()) &&
		                   vStyles[i].text_color == state.nodes[id].computedStyle().text_color &&
		                   vImg[i] == state.nodes[id].image_id;
		if (!equal) {
			mismatches++;
			if (logged < 8) {
				const bool recomputed = g_incrRecomputedNodes.count(id) > 0;
#if GEA_CSS_CUSTOM_PROPERTIES
				const std::string refs = (id >= 0 && id < kMaxNodes) ? g_nodeRefs[id].debugString() : std::string();
#else
				const std::string refs;
#endif
				GEA_STYLE_LOGW("gea.recincr", "  mismatch node=%d tag=%s class=[%s] incrRecomputed=%d refs=[%s]", id,
				               tagFromId(state.nodes[id].tag_id), state.classLists[id].value().c_str(), recomputed ? 1 : 0,
				               refs.c_str());
				logged++;
			}
		}
	}
	if (mismatches > 0)
		GEA_STYLE_LOGW("gea.recincr", "VERIFY MISMATCH: %d/%d nodes differ", mismatches, static_cast<int>(vIds.size()));
	else
		GEA_STYLE_LOGW("gea.recincr", "VERIFY OK: %d nodes identical", static_cast<int>(vIds.size()));
#endif
#if GEA_RECPROF
	const int64_t _batchUs = recNow() - _batchStart;
	if (_batchUs > 50000) {
		std::snprintf(g_recprofLast, sizeof g_recprofLast,
			"recompute=%lldus nodes=%d applyCalls=%d | reset=%lldus cand=%lldus apply=%lldus(var=%lldus filter=%lldus body=%lldus[bg=%lldus/%d xform=%lldus/%d len=%lldus/%d color=%lldus/%d simple=%lldus]) misc=%lldus pseudo=%lldus",
			static_cast<long long>(_batchUs), g_profNodes, g_profApplyCalls,
			static_cast<long long>(g_profResetUs), static_cast<long long>(g_profCandUs),
			static_cast<long long>(g_profApplyUs), static_cast<long long>(g_profVarUs),
			static_cast<long long>(g_profApplyUs - g_profVarUs - g_profBodyUs),
			static_cast<long long>(g_profBodyUs),
			static_cast<long long>(g_profBgUs), g_profBgCalls,
			static_cast<long long>(g_profXformUs), g_profXformCalls,
			static_cast<long long>(g_profLenUs), g_profLenCalls,
			static_cast<long long>(g_profColorUs), g_profColorCalls,
			static_cast<long long>(g_profBodyUs - g_profBgUs - g_profXformUs - g_profLenUs - g_profColorUs),
			static_cast<long long>(g_profMiscUs), static_cast<long long>(g_profPseudoUs));
		GEA_STYLE_LOGW("gea.recprof", "%s", g_recprofLast);
	}
#endif
	g_forceFullSubtreeMark.clear();
}

// Query hook for the last recompute-batch profile line (GEA_RECPROF builds).
extern "C" const char *gea_recprof_last()
{
#if GEA_RECPROF
	return g_recprofLast[0] ? g_recprofLast : nullptr;
#else
	return nullptr;
#endif
}

StyleSheet &StyleSheet::instance()
{
	static StyleSheet sheet;
	return sheet;
}

void Style::rotateDegrees(double value) const
{
	set(Property::TransformRotate, numericRotateTenths(value));
}

void Style::scale(double value) const
{
	const int scale = numericScalePermille(value);
	set(Property::TransformScaleX, scale);
	set(Property::TransformScaleY, scale);
}

void Style::cssRotateDegrees(double value) const
{
	if (!std::isfinite(value)) return;
	set(Property::RotatePresent, 1);
	set(Property::RotateAngle, numericRotateTenths(value));
	set(Property::RotateAxisX, 0); set(Property::RotateAxisY, 0); set(Property::RotateAxisZ, 1000000);
}

void Style::cssScale(double value) const
{
	if (!std::isfinite(value)) return;
	const int scale = roundToInt(std::clamp(value * 1000, -32768.0, 32767.0));
	set(Property::ScalePresent, 1);
	set(Property::ScaleX, scale); set(Property::ScaleY, scale); set(Property::ScaleZ, 1000);
}

void forgetNodeCssAnimations(int node)
{
#if GEA_CSS_ANIMATIONS
	cancelNodeCssAnimation(node);
	clearNodeCssTransitions(node);
	gea::css::AnimationEngine::instance().cancelNode(node);
#else
	(void)node;
#endif
}

void StyleSheet::clear()
{
	rules().clear();
#if GEA_CSS_ANIMATIONS
	keyframeRules().clear();
	nodeCssAnimations().clear();
	nodeCssTransitions().clear();
	g_cssAnimationNowMs = 0;
#endif
	g_ruleRegistrationBatchDepth = 0;
	g_ruleRegistrationRulesChanged = false;
	g_ruleRegistrationKeyframesChanged = false;
#if GEA_CSS_ANIMATIONS
	clearKeyframeRuleIndex();
#endif
	clearCssRuleTexts();
	compiledCssValues().clear();
	clearInlineCompiledStyleCache();
#if GEA_CSS_ANIMATIONS
	compiledCssAnimationSpecs().clear();
#endif
	clearCompiledCssBackgrounds();
	clearCompiledCssGridTemplates();
	clearCompiledCssLengthExpressions();
	clearCompiledCssLengthCache();
	clearCompiledCssColorCache();
	clearMediaConditionPlans();
#if GEA_CSS_ANIMATIONS
	gea::css::AnimationEngine::instance().clear();
#endif
	invalidateRuleIndex();
	clearSelectorPartsCache();
#if GEA_CSS_CUSTOM_PROPERTIES
	g_nodeRefOverflow.clear();
#endif
	clearCustomPropertyLookupCache();
#if GEA_CSS_CUSTOM_PROPERTIES
	for (auto &refs : g_nodeRefs) refs.reset();
#elif GEA_EMBEDDED_SHARED_STYLES
	for (auto &node : treeState().nodes) node.class_style_tracked = false;
#else
	std::fill(std::begin(g_nodeStyleTracked), std::end(g_nodeStyleTracked), false);
#endif
	g_pendingRecomputeMark.clear();
	g_forceFullSubtreeMark.clear();
	// clear() keeps capacity, so the rule tables would stay at the size of the
	// largest stylesheet any app registered (Sonora's left ~170 KB of PSRAM
	// behind its unload). An app's sheet is replaced whole here: release it.
	const auto release = [](auto &storage) { storage = std::remove_reference_t<decltype(storage)>{}; };
	release(rules());
	release(compiledCssValues());
	release(cssRuleTexts());
	activeRulePlanCache().release();
	activeRulePlanCacheLastHit() = static_cast<std::size_t>(-1);
	release(cachedStyleApplyOps());
	g_ruleIndex = RuleIndex{};
	recomputeAllClassStyles();
}

void StyleSheet::beginRuleRegistrationBatch()
{
	if (g_ruleRegistrationBatchDepth < 0x7FFF) ++g_ruleRegistrationBatchDepth;
}

void StyleSheet::endRuleRegistrationBatch()
{
	if (g_ruleRegistrationBatchDepth <= 0) return;
	--g_ruleRegistrationBatchDepth;
	if (g_ruleRegistrationBatchDepth == 0) flushRuleRegistrationBatch();
}

void StyleSheet::registerRule(const std::string &className, const std::string &property, const std::string &value, const std::string &media)
{
	rules().push_back(makeCssRule(CssRule::SelectorType::Class,
	                              CssRule::PseudoElement::None,
	                              CssText::view(className),
	                              CssText::copy(property),
	                              CssText::copy(rewriteCssEnvironment(value)),
	                              CssText::copy(media)));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerElementRule(const std::string &elementName, const std::string &property, const std::string &value, const std::string &media)
{
	rules().push_back(makeCssRule(CssRule::SelectorType::Element,
	                              CssRule::PseudoElement::None,
	                              CssText::view(elementName),
	                              CssText::copy(property),
	                              CssText::copy(rewriteCssEnvironment(value)),
	                              CssText::copy(media)));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerSelectorRule(const std::string &selector, const std::string &property, const std::string &value, const std::string &media)
{
	const SelectorTextSlice selectorSlice = selectorTextWithoutPseudo(selector.c_str(), selector.size());
	rules().push_back(makeCssRule(CssRule::SelectorType::Selector,
	                              selectorSlice.pseudo,
	                              CssText::view(selectorSlice.data, selectorSlice.length),
	                              CssText::copy(property),
	                              CssText::copy(rewriteCssEnvironment(value)),
	                              CssText::copy(media)));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerUserAgentElementRule(const std::string &elementName, const std::string &property, const std::string &value)
{
	CssRule rule = makeCssRule(CssRule::SelectorType::Element, CssRule::PseudoElement::None,
	    CssText::view(elementName), CssText::copy(property), CssText::copy(value), CssText::copy(std::string()));
	rule.userAgent = true;
	rules().push_back(rule);
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerKeyframeRule(const std::string &name, int offsetPermille, const std::string &property, const std::string &value)
{
	keyframeRules().push_back(makeCssKeyframeRule(CssText::view(name), offsetPermille, CssText::view(property), CssText::copy(value)));
	noteKeyframeRuleRegistrationChanged();
}

void StyleSheet::registerStaticRule(const char *className, const char *property, const char *value, const char *media)
{
	rules().push_back(makeCssRule(CssRule::SelectorType::Class,
	                              CssRule::PseudoElement::None,
	                              CssText::literal(className),
	                              CssText::literal(property),
	                              hasCssEnvironment(value) ? CssText::copy(rewriteCssEnvironment(value)) : CssText::literal(value),
	                              CssText::literal(media)));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerStaticElementRule(const char *elementName, const char *property, const char *value, const char *media)
{
	rules().push_back(makeCssRule(CssRule::SelectorType::Element,
	                              CssRule::PseudoElement::None,
	                              CssText::literal(elementName),
	                              CssText::literal(property),
	                              hasCssEnvironment(value) ? CssText::copy(rewriteCssEnvironment(value)) : CssText::literal(value),
	                              CssText::literal(media)));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerStaticSelectorRule(const char *selector, const char *property, const char *value, const char *media)
{
	const char *selectorText = selector ? selector : "";
	const SelectorTextSlice selectorSlice = selectorTextWithoutPseudo(selectorText, std::strlen(selectorText));
	rules().push_back(makeCssRule(CssRule::SelectorType::Selector,
	                              selectorSlice.pseudo,
	                              CssText::view(selectorSlice.data, selectorSlice.length),
	                              CssText::literal(property),
	                              hasCssEnvironment(value) ? CssText::copy(rewriteCssEnvironment(value)) : CssText::literal(value),
	                              CssText::literal(media)));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerStaticKeyframeRule(const char *name, int offsetPermille, const char *property, const char *value)
{
	keyframeRules().push_back(makeCssKeyframeRule(CssText::literal(name), offsetPermille, CssText::literal(property), CssText::literal(value)));
	noteKeyframeRuleRegistrationChanged();
}

void StyleSheet::registerStaticPropertyKeyframeRule(const char *name, int offsetPermille, Property property, int value)
{
	keyframeRules().push_back(makeStaticPropertyKeyframeRule(name, offsetPermille, property, value));
	noteKeyframeRuleRegistrationChanged();
}

void StyleSheet::registerStaticColorKeyframeRule(const char *name,
                                                 int offsetPermille,
                                                 StaticStyleColorProperty property,
                                                 int r,
                                                 int g,
                                                 int b,
                                                 int a)
{
	keyframeRules().push_back(makeStaticColorKeyframeRule(name, offsetPermille, property, r, g, b, a));
	noteKeyframeRuleRegistrationChanged();
}

void StyleSheet::registerStaticColorVarKeyframeRule(const char *name,
                                                    int offsetPermille,
                                                    StaticStyleColorProperty property,
                                                    const char *varName,
                                                    bool hasFallback,
                                                    int r,
                                                    int g,
                                                    int b,
                                                    int a)
{
	keyframeRules().push_back(makeStaticColorVarKeyframeRule(name,
	                                                        offsetPermille,
	                                                        property,
	                                                        varName,
	                                                        hasFallback,
	                                                        r,
	                                                        g,
	                                                        b,
	                                                        a));
	noteKeyframeRuleRegistrationChanged();
}

void StyleSheet::registerStaticLengthKeyframeRule(const char *name,
                                                  int offsetPermille,
                                                  StaticStyleLengthProperty property,
                                                  StaticStyleLengthUnit unit,
                                                  float value)
{
	keyframeRules().push_back(makeStaticLengthKeyframeRule(name, offsetPermille, property, StaticStyleLengthSpec{unit, value}));
	noteKeyframeRuleRegistrationChanged();
}

void StyleSheet::registerStaticLengthSpecKeyframeRule(const char *name,
                                                      int offsetPermille,
                                                      StaticStyleLengthProperty property,
                                                      StaticStyleLengthSpec length)
{
	keyframeRules().push_back(makeStaticLengthKeyframeRule(name, offsetPermille, property, length));
	noteKeyframeRuleRegistrationChanged();
}

void StyleSheet::registerStaticFilterBlurKeyframeRule(const char *name,
                                                      int offsetPermille,
                                                      StaticStyleLengthSpec radius)
{
	keyframeRules().push_back(makeStaticFilterBlurKeyframeRule(name, offsetPermille, radius));
	noteKeyframeRuleRegistrationChanged();
}

void StyleSheet::registerStaticTransformKeyframeRule(const char *name,
                                                     int offsetPermille,
                                                     std::uint16_t flags,
                                                     int rotateX,
                                                     int rotateY,
                                                     int rotateZ,
                                                     StaticStyleLengthSpec translateX,
                                                     StaticStyleLengthSpec translateY,
                                                     StaticStyleLengthSpec translateZ,
                                                     int scaleX,
                                                     int scaleY,
                                                     int scaleZ)
{
	keyframeRules().push_back(makeStaticTransformKeyframeRule(name,
	                                                        offsetPermille,
	                                                        flags,
	                                                        rotateX,
	                                                        rotateY,
	                                                        rotateZ,
	                                                        translateX,
	                                                        translateY,
	                                                        translateZ,
	                                                        scaleX,
	                                                        scaleY,
	                                                        scaleZ));
	noteKeyframeRuleRegistrationChanged();
}

void StyleSheet::registerStaticPropertyRule(StaticStyleSelectorKind selectorKind,
                                            const char *selector,
                                            Property property,
                                            int value,
                                            const char *media)
{
	rules().push_back(makeDirectPropertyCssRule(selectorKind, selector, property, value, media));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerStaticPropertyGroupRule(StaticStyleSelectorKind selectorKind,
                                                 const char *selector,
                                                 std::initializer_list<StaticStylePropertyValue> properties,
                                                 const char *media)
{
	rules().push_back(makeDirectPropertyGroupCssRule(selectorKind, selector, properties, media));
	noteStyleRuleRegistrationChanged();
}

std::uint16_t StyleSheet::registerStaticSelectorPlan(const char *selector,
                                                     std::initializer_list<StaticStyleSelectorPartSpec> parts)
{
	return storeStaticSelectorPlan(selector, parts);
}

std::uint16_t StyleSheet::registerStaticMediaConditionPlan(const char *condition,
                                                           std::initializer_list<StaticStyleMediaQuerySpec> queries)
{
	return storeStaticMediaConditionPlan(condition, queries);
}

void StyleSheet::registerStaticColorRule(StaticStyleSelectorKind selectorKind,
                                         const char *selector,
                                         StaticStyleColorProperty property,
                                         int r,
                                         int g,
                                         int b,
                                         int a,
                                         const char *media)
{
	rules().push_back(makeStaticColorCssRule(selectorKind, selector, property, r, g, b, a, media));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerStaticColorVarRule(StaticStyleSelectorKind selectorKind,
                                            const char *selector,
                                            StaticStyleColorProperty property,
                                            const char *name,
                                            bool hasFallback,
                                            int r,
                                            int g,
                                            int b,
                                            int a,
                                            const char *media)
{
	rules().push_back(makeStaticColorVarCssRule(selectorKind,
	                                           selector,
	                                           property,
	                                           name,
	                                           hasFallback,
	                                           r,
	                                           g,
	                                           b,
	                                           a,
	                                           media));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerStaticLengthRule(StaticStyleSelectorKind selectorKind,
                                          const char *selector,
                                          StaticStyleLengthProperty property,
                                          StaticStyleLengthUnit unit,
                                          float value,
                                          const char *media)
{
	rules().push_back(makeStaticLengthCssRule(selectorKind, selector, property, unit, value, media));
	noteStyleRuleRegistrationChanged();
}

std::uint16_t StyleSheet::registerStaticLengthExpression(StaticStyleLengthExpressionKind kind,
                                                         StaticStyleLengthSpec a,
                                                         StaticStyleLengthSpec b,
                                                         StaticStyleLengthSpec c,
                                                         float scalar,
                                                         const char *name,
                                                         bool hasFallback)
{
	CssLengthExpression expression;
	expression.kind = cssLengthExpressionKindForStatic(kind);
	expression.a = cssLengthSpecForStatic(a);
	expression.b = cssLengthSpecForStatic(b);
	expression.c = cssLengthSpecForStatic(c);
	expression.scalar = scalar;
	if (kind == StaticStyleLengthExpressionKind::Var) {
		expression.nameAtom = internCssAtom(name ? name : "");
		expression.hasFallback = hasFallback ? 1 : 0;
	}
	return storeCompiledCssLengthExpression(expression);
}

void StyleSheet::registerStaticLengthSpecRule(StaticStyleSelectorKind selectorKind,
                                              const char *selector,
                                              StaticStyleLengthProperty property,
                                              StaticStyleLengthSpec length,
                                              const char *media)
{
	rules().push_back(makeStaticLengthSpecCssRule(selectorKind, selector, property, length, media));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerStaticFontFamilyRule(StaticStyleSelectorKind selectorKind,
                                              const char *selector,
                                              const char *family,
                                              const char *media)
{
	rules().push_back(makeStaticFontFamilyCssRule(selectorKind, selector, family, media));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerStaticLineHeightRule(StaticStyleSelectorKind selectorKind,
                                              const char *selector,
                                              StaticStyleLineHeightKind kind,
                                              StaticStyleLengthSpec value,
                                              const char *media)
{
	rules().push_back(makeStaticLineHeightCssRule(selectorKind, selector, kind, value, media));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerStaticFlexRule(StaticStyleSelectorKind selectorKind,
                                        const char *selector,
                                        int grow,
                                        StaticStyleLengthSpec basis,
                                        bool hasBasis,
                                        const char *media)
{
	rules().push_back(makeStaticFlexCssRule(selectorKind, selector, grow, basis, hasBasis, media));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerStaticBorderRule(StaticStyleSelectorKind selectorKind,
                                          const char *selector,
                                          StaticStyleLengthSpec width,
                                          int r,
                                          int g,
                                          int b,
                                          int a,
                                          const char *media)
{
	rules().push_back(makeStaticBorderCssRule(selectorKind, selector, width, r, g, b, a, media));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerStaticBorderRadiusRule(StaticStyleSelectorKind selectorKind,
                                                const char *selector,
                                                StaticStyleLengthSpec topLeft,
                                                StaticStyleLengthSpec topRight,
                                                StaticStyleLengthSpec bottomRight,
                                                StaticStyleLengthSpec bottomLeft,
                                                const char *media)
{
	rules().push_back(makeStaticBorderRadiusCssRule(selectorKind, selector, topLeft, topRight, bottomRight, bottomLeft, media));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerStaticBorderRadiusCornerRule(StaticStyleSelectorKind selectorKind,
                                                      const char *selector,
                                                      StaticStyleBorderRadiusCorner corner,
                                                      StaticStyleLengthSpec radius,
                                                      const char *media)
{
	rules().push_back(makeStaticBorderRadiusCornerCssRule(selectorKind, selector, corner, radius, media));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerStaticFilterBlurRule(StaticStyleSelectorKind selectorKind,
                                              const char *selector,
                                              StaticStyleLengthSpec radius,
                                              const char *media)
{
	rules().push_back(makeStaticFilterBlurCssRule(selectorKind, selector, radius, media));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerStaticBoxShadowNoneRule(StaticStyleSelectorKind selectorKind,
                                                 const char *selector,
                                                 const char *media)
{
	rules().push_back(makeStaticBoxShadowNoneCssRule(selectorKind, selector, media));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerStaticBackgroundRule(StaticStyleSelectorKind selectorKind,
                                              const char *selector,
                                              StaticStyleLinearGradient gradient,
                                              StaticStyleLinearGradient overlayGradient,
                                              bool hasOverlayGradient,
                                              StaticStyleBackgroundGridLine gridX,
                                              StaticStyleBackgroundGridLine gridY,
                                              const char *media, bool imageOnly)
{
	rules().push_back(makeStaticBackgroundCssRule(selectorKind,
	                                             selector,
	                                             gradient,
	                                             overlayGradient,
	                                             hasOverlayGradient,
	                                             gridX,
	                                             gridY,
	                                             media, imageOnly));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerStaticBackgroundFullRule(StaticStyleSelectorKind selectorKind,
                                                  const char *selector,
                                                  StaticStyleLinearGradientRef gradient,
                                                  StaticStyleLinearGradientRef overlayGradient,
                                                  bool hasOverlayGradient,
                                                  StaticStyleRadialGradientRef radialGradient,
                                                  StaticStyleBackgroundGridLine gridX,
                                                  StaticStyleBackgroundGridLine gridY,
                                                  const char *media, bool imageOnly)
{
	rules().push_back(makeStaticBackgroundFullCssRule(selectorKind,
	                                                 selector,
	                                                 gradient,
	                                                 overlayGradient,
	                                                 hasOverlayGradient,
	                                                 radialGradient,
	                                                 gridX,
	                                                 gridY,
	                                                 media, imageOnly));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerStaticBackgroundSizeRule(StaticStyleSelectorKind selectorKind,
                                                  const char *selector,
                                                  StaticStyleLengthSpec stepX,
                                                  StaticStyleLengthSpec stepY,
                                                  const char *media)
{
	rules().push_back(makeStaticBackgroundSizeCssRule(selectorKind, selector, stepX, stepY, media));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerStaticAnimationRule(StaticStyleSelectorKind selectorKind,
                                             const char *selector,
                                             const char *name,
                                             std::uint32_t durationMs,
                                             std::uint32_t delayMs,
                                             int iterations,
                                             StaticStyleAnimationDirection direction,
                                             StaticStyleAnimationFill fill,
                                             StaticStyleAnimationEasing easing,
                                             const char *media)
{
#if GEA_CSS_ANIMATIONS
	rules().push_back(makeStaticAnimationCssRule(selectorKind,
	                                           selector,
	                                           name,
	                                           durationMs,
	                                           delayMs,
	                                           iterations,
	                                           direction,
	                                           fill,
	                                           easing,
	                                           media));
	noteStyleRuleRegistrationChanged();
#endif
}

void StyleSheet::registerStaticCustomLengthRule(StaticStyleSelectorKind selectorKind,
                                                const char *selector,
                                                const char *name,
                                                StaticStyleLengthSpec length,
                                                const char *media)
{
	rules().push_back(makeStaticCustomLengthCssRule(selectorKind, selector, name, length, media));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerStaticCustomColorRule(StaticStyleSelectorKind selectorKind,
                                               const char *selector,
                                               const char *name,
                                               int r,
                                               int g,
                                               int b,
                                               int a,
                                               const char *media)
{
	rules().push_back(makeStaticCustomColorCssRule(selectorKind, selector, name, r, g, b, a, media));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerStaticTransformRule(StaticStyleSelectorKind selectorKind,
                                             const char *selector,
                                             std::uint16_t flags,
                                             int rotateX,
                                             int rotateY,
                                             int rotateZ,
                                             StaticStyleLengthSpec translateX,
                                             StaticStyleLengthSpec translateY,
                                             StaticStyleLengthSpec translateZ,
                                             int scaleX,
                                             int scaleY,
                                             const char *media,
                                             int scaleZ)
{
	rules().push_back(makeStaticTransformCssRule(selectorKind,
	                                            selector,
	                                            flags,
	                                            rotateX,
	                                            rotateY,
	                                            rotateZ,
	                                            translateX,
	                                            translateY,
	                                            translateZ,
	                                            scaleX,
	                                            scaleY,
	                                            scaleZ,
	                                            media));
	{
		static const bool gTraceCube = std::getenv("GEA_DEBUG_CUBE") != nullptr;
		if (gTraceCube)
			std::printf("[cube] registerStaticTransformRule sel=%s flags=%u rx=%d ry=%d rz=%d tzUnit=%d tzVal=%.2f\n",
			            selector ? selector : "(null)", static_cast<unsigned>(flags), rotateX, rotateY, rotateZ,
			            static_cast<int>(translateZ.unit), static_cast<double>(translateZ.value));
	}
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerStaticOriginRule(StaticStyleSelectorKind selectorKind,
                                          const char *selector,
                                          StaticStyleOriginProperty property,
                                          int xPermille,
                                          int yPermille,
                                          const char *media)
{
	rules().push_back(makeStaticOriginCssRule(selectorKind, selector, property, xPermille, yPermille, media));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::registerStaticGridTemplateRule(StaticStyleSelectorKind selectorKind,
                                                const char *selector,
                                                StaticStyleGridTemplateProperty property,
                                                std::initializer_list<StaticStyleGridTemplateTrack> tracks,
                                                const char *media)
{
	rules().push_back(makeStaticGridTemplateCssRule(selectorKind, selector, property, tracks, media));
	noteStyleRuleRegistrationChanged();
}

void StyleSheet::applyClass(NodeHandle node, const std::string &className) const
{
	if (!node) return;
	setClassName(node, className);
}

void StyleSheet::setClassName(NodeHandle node, const std::string &className) const
{
	if (!node) return;
	Tree::instance().setClassName(node.id(), className);
}

bool StyleSheet::applyPixelLengthProperty(NodeHandle node, StyleDeclaration declaration, double value) const
{
	if (!node || !std::isfinite(value)) return false;
	// A compiled `${value}px` has the same unit as a parsed CSS length. In
	// particular, use the size/position rules that clear competing percentage
	// values and preserve length expressions; a raw numeric setter cannot do that.
	const CssLengthSpec length{static_cast<float>(value), CssLengthUnit::Px};
	if (applyRuntimeSizeValue(node, declaration, length, StyleApplicationSource::Inline) ||
	    applyRuntimePositionOffsetValue(node, declaration, length, StyleApplicationSource::Inline) ||
	    applyRuntimeLengthValue(node, declaration, length, StyleApplicationSource::Inline)) return true;
	if (declaration == CssDeclarationId::Padding || declaration == CssDeclarationId::Margin) {
		for (int side = 0; side < 4; ++side) setBoxLengthValue(node, declaration == CssDeclarationId::Padding, side, length, StyleApplicationSource::Inline);
		return true;
	}
	if (declaration == CssDeclarationId::BorderRadius) {
		for (int corner = 0; corner < 4; ++corner) setCompiledBorderRadiusCornerValue(node, corner, length, StyleApplicationSource::Inline);
		return true;
	}
	if (declaration >= CssDeclarationId::BorderTopLeftRadius && declaration <= CssDeclarationId::BorderBottomLeftRadius) {
		setCompiledBorderRadiusCornerValue(node, static_cast<int>(declaration) - static_cast<int>(CssDeclarationId::BorderTopLeftRadius), length, StyleApplicationSource::Inline);
		return true;
	}
	return false;
}

bool StyleSheet::applyNumberProperty(const NodeHandle &node, const char *property, double value) const
{
	return applyNumberPropertyWithSource(node, property, value, StyleApplicationSource::Inline);
}

bool StyleSheet::applyNumberProperty(const NodeHandle &node, StyleDeclaration declaration, double value) const
{
	return applyNumberDeclarationWithSource(node, declaration, value, StyleApplicationSource::Inline);
}

bool StyleSheet::removeProperty(NodeHandle node, const std::string &property) const
{
	return removeInlineStyleProperty(node, property);
}

void StyleSheet::applyProperty(NodeHandle node, StyleDeclaration declaration, const std::string &value) const
{
	if (hasCssEnvironment(value.c_str())) {
		applyPropertyWithSource(node, declaration, rewriteCssEnvironment(value), StyleApplicationSource::Inline);
		return;
	}
	applyPropertyWithSource(node, declaration, value, StyleApplicationSource::Inline);
}

void StyleSheet::applyProperty(NodeHandle node, const char *property, const std::string &value) const
{
	if (hasCssEnvironment(value.c_str())) {
		applyPropertyWithSource(node, property, rewriteCssEnvironment(value), StyleApplicationSource::Inline);
		return;
	}
	applyPropertyWithSource(node, property, value, StyleApplicationSource::Inline);
}

void StyleSheet::applyProperty(NodeHandle node, const std::string &property, const std::string &value) const
{
	applyProperty(node, property.c_str(), value);
}

void StyleSheet::hoverChanged() const
{
	rebuildRuleIndexIfNeeded();
	if (!g_ruleIndex.hasHoverRules) return;
	// Hover can change ancestor selectors and inherited/custom properties.
	// Matching depends on pointer state, not just the class/tag signature.
	clearActiveRulePlanCache();
	recomputeAllClassStyles();
}

void StyleSheet::recomputeSubtree(int nodeId) const
{
	recomputeSubtreeClassStyles(nodeId);
}

void StyleSheet::recomputeSiblingsFrom(int nodeId) const
{
	rebuildRuleIndexIfNeeded();
	if (!g_ruleIndex.hasSiblingRules) return;
	auto &state = treeState();
	// ::before/::after nodes take their style from the owner's rule plan, not
	// their own tag, so they are skipped like in recomputeSubtreeClassStyles.
	for (int sibling = nodeId; sibling >= 0 && sibling < state.nodeCount; sibling = state.nodes[sibling].next_sibling) {
		if (isGeneratedPseudoNode(state.nodes[sibling])) continue;
		recomputeSubtreeClassStyles(sibling);
	}
}

void StyleSheet::startCssAnimations(std::uint32_t nowMs) const
{
#if GEA_CSS_ANIMATIONS
	g_cssAnimationNowMs = nowMs;
	for (auto &entry : nodeCssAnimations()) {
		if (!entry.started) startAnimationForNode(entry, nowMs);
	}
#else
	(void)nowMs;
#endif
}

void Tree::setClassName(int node, const std::string &className)
{
	setClassName(node, className.c_str());
}

void Tree::setClassName(int node, const char *className)
{
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return;
	// Capture the old classes before mutating, so the incremental recompute can tell
	// whether this change could flip a descendant-combinator match (added OR removed).
	const NodeClassSnapshot oldTokens(state.classLists[node]);
	const bool changed = state.classLists[node].set(className);
	if (!changed) return;
	noteClassMutationForIncremental(node, oldTokens);
	syncNodeClassAttribute(node);
	recomputeSubtreeClassStyles(node);
}

// Global tag-string table. A std::deque keeps element addresses stable across
// growth, so tagFromId can hand out c_str() pointers that stay valid. Index 0
// is the empty tag, matching Node::tag_id's zero default.
namespace {
// tagFromId runs for every node on every frame. Without hardware atomics
// (ESP32-S3) a guarded function-local static takes an RTOS mutex on each
// access, so later calls read the table through an acquire-loaded pointer.
std::deque<std::string> &tagTable()
{
	static std::atomic<std::deque<std::string> *> ready{nullptr};
	if (auto *table = ready.load(std::memory_order_acquire)) return *table;
	// Index 1 is "window" whatever the app declares first: node_model.h's
	// kWindowTagId tests `<window>` (a detached viewport root) by this id.
	static std::deque<std::string> table = {std::string(), std::string("window")};
	ready.store(&table, std::memory_order_release);
	return table;
}
}  // namespace

int16_t internTag(const char *tag)
{
	const char *s = tag ? tag : "";
	auto &table = tagTable();
	for (std::size_t i = 0; i < table.size(); i++) {
		if (table[i] == s) return static_cast<int16_t>(i);
	}
	table.emplace_back(s);
	return static_cast<int16_t>(table.size() - 1);
}

const char *tagFromId(int16_t id)
{
	auto &table = tagTable();
	if (id < 0 || static_cast<std::size_t>(id) >= table.size()) return "";
	return table[static_cast<std::size_t>(id)].c_str();
}

// ---- RareStyle pool ---------------------------------------------------------
// Cold style fields, pooled and keyed by ComputedStyle::rare_style. The pool can
// keep a target-sized first tier in SRAM and spill to a deque; a free list keeps
// handles reused.
// rareStylePool() + rstyle() are now inline in node_model.h (hot read path). The
// free list stays here — only rstyleMut/releaseRareStyle/resetRareStylePool use it.
// When GEA_EMBEDDED_RARE_STYLE_INLINE is enabled, the rare fields are embedded in
// ComputedStyle, so these become trivial (rstyleMut returns the embedded struct;
// release/reset are no-ops) and the pool + free list are compiled out.
#if GEA_CSS_RARE_STYLE && !GEA_EMBEDDED_RARE_STYLE_INLINE
namespace {
std::vector<int16_t> &rareStyleFreeList()
{
	static std::vector<int16_t> freeList;
	return freeList;
}
}  // namespace
#endif

RareStyle &rstyleMut(ComputedStyle &style)
{
#if GEA_CSS_RARE_STYLE
	// rstyleMut is also used by native setup/tests that write transform fields
	// directly, bypassing Tree::setStyle's transform-cache invalidation.
#if GEA_CSS_TRANSFORMS
	auto &state = treeState();
	state.transformScanSerial = ~0ull;
	state.transformScanValid = false;
#endif
#if GEA_EMBEDDED_RARE_STYLE_INLINE
	return style.rare;
#else
	auto &pool = rareStylePool();
	if (style.rare_style >= 0) return pool[static_cast<std::size_t>(style.rare_style)];
	int16_t handle;
	auto &freeList = rareStyleFreeList();
	if (!freeList.empty()) {
		handle = freeList.back();
		freeList.pop_back();
	} else {
		handle = static_cast<int16_t>(pool.size());
		pool.emplace_back();
	}
	style.rare_style = handle;
	return pool[static_cast<std::size_t>(handle)];
#endif
#else
	(void)style;
	static RareStyle empty;
	return empty;
#endif
}

void releaseRareStyle(int16_t &handle)
{
#if GEA_CSS_RARE_STYLE
#if GEA_EMBEDDED_RARE_STYLE_INLINE
	(void)handle;  // embedded rare is freed with the node; nothing to release
#else
	if (handle < 0) return;
	rareStylePool()[static_cast<std::size_t>(handle)] = RareStyle{};  // clear for reuse
	rareStyleFreeList().push_back(handle);
	handle = -1;
#endif
#else
	(void)handle;
#endif
}

void resetRareStylePool()
{
#if GEA_CSS_RARE_STYLE
#if GEA_EMBEDDED_RARE_STYLE_INLINE
	// rare fields are embedded per-node; there is no shared pool to reset.
#else
	rareStylePool().clear();
	rareStyleFreeList().clear();
#endif
#else

#endif
}

void Tree::setTagName(int node, const char *tagName)
{
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return;
	const int16_t id = internTag(tagName ? tagName : "");
	if (state.nodes[node].tag_id == id) return;
	const bool wasDetached = gea::embedded::ui::isDetachedRoot(state.nodes[node]);
	state.nodes[node].tag_id = id;
	if (wasDetached != gea::embedded::ui::isDetachedRoot(state.nodes[node])) noteDetachedRootTagChanged(node, wasDetached);
#if GEA_UI_SVG
	svg::noteTagChanged(node);
#endif
	g_ancestorFilter.invalidate();
	recomputeSubtreeClassStyles(node);
}

const char *Tree::tagName(int node) const
{
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return "";
	return tagFromId(state.nodes[node].tag_id);
}

int Tree::generatedPseudoChild(int node, bool before) const
{
#if GEA_CSS_PSEUDO_ELEMENTS
	return findPseudoChild(node, before ? CssRule::PseudoElement::Before : CssRule::PseudoElement::After);
#else
	(void)node;
	(void)before;
	return -1;
#endif
}

bool Tree::addClass(int node, const std::string &token)
{
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return false;
	const NodeClassSnapshot oldTokens(state.classLists[node]);
	if (!state.classLists[node].add(token)) return false;
	noteClassMutationForIncremental(node, oldTokens);
	syncNodeClassAttribute(node);
	recomputeSubtreeClassStyles(node);
	return true;
}

bool Tree::removeClass(int node, const std::string &token)
{
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return false;
	const NodeClassSnapshot oldTokens(state.classLists[node]);
	if (!state.classLists[node].remove(token)) return false;
	noteClassMutationForIncremental(node, oldTokens);
	syncNodeClassAttribute(node);
	recomputeSubtreeClassStyles(node);
	return true;
}

bool Tree::toggleClass(int node, const std::string &token)
{
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return false;
	const NodeClassSnapshot oldTokens(state.classLists[node]);
	const bool willContain = !state.classLists[node].contains(token);
	if (willContain) {
		if (!state.classLists[node].add(token)) return false;
	} else {
		if (!state.classLists[node].remove(token)) return false;
	}
	noteClassMutationForIncremental(node, oldTokens);
	syncNodeClassAttribute(node);
	recomputeSubtreeClassStyles(node);
	return willContain;
}

bool Tree::toggleClass(int node, const std::string &token, bool force)
{
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return false;
	const NodeClassSnapshot oldTokens(state.classLists[node]);
	const bool changed = force ? state.classLists[node].add(token) : state.classLists[node].remove(token);
	if (changed) {
		noteClassMutationForIncremental(node, oldTokens);
		syncNodeClassAttribute(node);
		recomputeSubtreeClassStyles(node);
	}
	return force ? state.classLists[node].contains(token) : false;
}

void Tree::clearClasses(int node)
{
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return;
	if (state.classLists[node].empty()) {
		syncNodeClassAttribute(node);
		return;
	}
	const NodeClassSnapshot oldTokens(state.classLists[node]);
	state.classLists[node].clear();
	noteClassMutationForIncremental(node, oldTokens);
	syncNodeClassAttribute(node);
	recomputeSubtreeClassStyles(node);
}

bool Tree::hasClass(int node, const std::string &token) const
{
	auto &state = treeState();
	return node >= 0 && node < state.nodeCount && state.classLists[node].contains(token);
}

std::string Tree::className(int node) const
{
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount) return std::string();
	return state.classLists[node].value();
}

void rescaleInlineCssPixels()
{
	auto &state = treeState();
	for (int node = 0; node < state.nodeCount; ++node) {
		auto *rare = rareDataFor(node);
		if (!rare) continue;
		auto &values = rare->inlineStyles;
		for (std::size_t i = 0; i < values.size(); ++i) {
			const Property property = values.at(i).property;
			float pixels;
			if (!values.getCssPixels(property, pixels)) continue;
			const CssLengthSpec length{pixels, CssLengthUnit::Px};
			const bool border = property == Property::BorderWidth || property == Property::BorderTopWidth ||
			    property == Property::BorderRightWidth || property == Property::BorderBottomWidth || property == Property::BorderLeftWidth;
			int resolved = border ? resolveBorderWidth(length, node) : property == Property::FontSize
			    ? resolveFontSizeLength(length, node) : resolveCompiledLengthForNode(length, node, LengthAxis::None);
			if (property >= Property::PaddingTop && property <= Property::PaddingLeft) resolved = std::max(0, resolved);
			values.set(property, resolved);
			values.setCssPixels(property, pixels);
		}
	}
}

void setViewportMetrics(int width, int height, double devicePixelRatio)
{
	g_viewport_width = width;
	g_viewport_height = height;
	g_device_pixel_ratio = sanitizedDevicePixelRatio(devicePixelRatio);
	clearStaticLengthExpressionResolutionCache();
	rescaleInlineCssPixels();
	invalidateRuleIndex();
	recomputeAllClassStyles();
}

double devicePixelRatio()
{
	return g_device_pixel_ratio;
}

void setDevicePixelRatio(double devicePixelRatio)
{
	const double sanitized = sanitizedDevicePixelRatio(devicePixelRatio);
	if (sanitized == g_device_pixel_ratio) return;
	g_device_pixel_ratio = sanitized;
	clearStaticLengthExpressionResolutionCache();
	rescaleInlineCssPixels();
	invalidateRuleIndex();
	recomputeAllClassStyles();
}

void setSafeAreaInsetBottom(int inset)
{
	g_safe_area_inset_bottom = inset > 0 ? inset : 0;
}

int safeAreaInsetBottom()
{
	return g_safe_area_inset_bottom;
}

namespace {

double sanitizedInset(double value)
{
	return std::isfinite(value) && value > 0.0 ? value : 0.0;
}

// "40px", "12.5px": the inset as a CSS length.
std::string insetText(double value)
{
	char text[32];
	std::snprintf(text, sizeof text, "%gpx", value);
	return text;
}

// The env() names the engine knows: safe-area-inset-<side>.
bool isSafeAreaEnvironmentName(const char *name, std::size_t length)
{
	static constexpr const char kPrefix[] = "safe-area-inset-";
	constexpr std::size_t kPrefixLength = sizeof kPrefix - 1;
	if (length <= kPrefixLength) return false;
	for (std::size_t i = 0; i < kPrefixLength; ++i)
		if (std::tolower(static_cast<unsigned char>(name[i])) != kPrefix[i]) return false;
	const std::size_t sideLength = length - kPrefixLength;
	char side[8] = {};
	if (sideLength >= sizeof side) return false;
	for (std::size_t i = 0; i < sideLength; ++i)
		side[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(name[kPrefixLength + i])));
	return std::strcmp(side, "top") == 0 || std::strcmp(side, "right") == 0 ||
	       std::strcmp(side, "bottom") == 0 || std::strcmp(side, "left") == 0;
}

bool isCssIdentifierChar(char c)
{
	return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_';
}

}  // namespace

void setSafeAreaInsets(const SafeAreaInsets &insets)
{
	const SafeAreaInsets next{sanitizedInset(insets.top), sanitizedInset(insets.right),
	                          sanitizedInset(insets.bottom), sanitizedInset(insets.left)};
	if (next.top == g_safeAreaInsets.top && next.right == g_safeAreaInsets.right &&
	    next.bottom == g_safeAreaInsets.bottom && next.left == g_safeAreaInsets.left)
		return;
	g_safeAreaInsets = next;
#if GEA_CSS_CUSTOM_PROPERTIES
	auto &store = environmentProperties();
	setCustomPropertyValue(store, internCssAtom("--safe-area-inset-top"), insetText(next.top));
	setCustomPropertyValue(store, internCssAtom("--safe-area-inset-right"), insetText(next.right));
	setCustomPropertyValue(store, internCssAtom("--safe-area-inset-bottom"), insetText(next.bottom));
	setCustomPropertyValue(store, internCssAtom("--safe-area-inset-left"), insetText(next.left));
	clearStaticLengthExpressionResolutionCache();
	recomputeAllClassStyles();
#endif
}

SafeAreaInsets safeAreaInsets()
{
	return g_safeAreaInsets;
}

bool hasCssEnvironment(const char *value)
{
	return value && std::strstr(value, "env(") != nullptr;
}

std::string rewriteCssEnvironment(const std::string &value)
{
	if (value.find("env(") == std::string::npos) return value;
	std::string out;
	out.reserve(value.size() + 8);
	std::size_t cursor = 0;
	while (cursor < value.size()) {
		const std::size_t at = value.find("env(", cursor);
		if (at == std::string::npos) {
			out.append(value, cursor, std::string::npos);
			break;
		}
		// env( as a function of its own, not the tail of a longer name.
		const bool boundary = at == 0 || !isCssIdentifierChar(value[at - 1]);
		std::size_t nameStart = at + 4;
		while (nameStart < value.size() && (value[nameStart] == ' ' || value[nameStart] == '\t')) ++nameStart;
		std::size_t nameEnd = nameStart;
		while (nameEnd < value.size() && isCssIdentifierChar(value[nameEnd])) ++nameEnd;
		if (boundary && isSafeAreaEnvironmentName(value.data() + nameStart, nameEnd - nameStart)) {
			out.append(value, cursor, at - cursor);
			out += "var(--";
			for (std::size_t i = nameStart; i < nameEnd; ++i)
				out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(value[i]))));
			cursor = nameEnd;
			continue;
		}
		out.append(value, cursor, at + 4 - cursor);
		cursor = at + 4;
	}
	return out;
}

// C ABI shims are kept for older generated code, but C++ code should call the
// namespaced functions above.
extern "C" void gea_style_set_viewport_metrics(int width, int height, double devicePixelRatio)
{
	gea::embedded::ui::setViewportMetrics(width, height, devicePixelRatio);
}

extern "C" double gea_style_get_device_pixel_ratio()
{
	return gea::embedded::ui::devicePixelRatio();
}

extern "C" void gea_style_set_device_pixel_ratio(double devicePixelRatio)
{
	gea::embedded::ui::setDevicePixelRatio(devicePixelRatio);
}

// Physical-pixel height reserved at the bottom of the panel for a
// platform-drawn overlay (geaos home button). Set once by the target;
// read by the virtual keyboard so it floats above the overlay instead
// of being painted over by it.
extern "C" void gea_style_set_safe_area_inset_bottom(int inset)
{
	gea::embedded::ui::setSafeAreaInsetBottom(inset);
}

extern "C" int gea_style_get_safe_area_inset_bottom()
{
	return gea::embedded::ui::safeAreaInsetBottom();
}

// Backward-compatible entry point for targets that have no DPR concept yet.
extern "C" void gea_style_set_viewport_size(int width, int height)
{
	gea::embedded::ui::setViewportMetrics(width, height, 1.0);
}

#if defined(GEA_NATIVE_DEBUGGER) && GEA_NATIVE_DEBUGGER
// Edit the real cascade, retaining declaration order and selector identity.
bool debuggerSetCssRule(const std::string &selector, const std::string &media,
                        const std::string &property, const std::string &value)
{
	auto &list = rules();
	int found = -1, owner = -1;
	for (int i = 0; i < static_cast<int>(list.size()); ++i) {
		const auto &rule = list[i];
		if (rule.userAgent || rule.debuggerSelector != selector || cssRuleTextForHandle(rule.mediaText).str() != media) continue;
		owner = i;
		if (cssRuleTextForHandle(rule.propertyText).str() == property) found = i;
	}
	if (owner < 0) return false;
	if (value.empty()) {
		list.erase(std::remove_if(list.begin(), list.end(), [&](const CssRule &rule) {
			return !rule.userAgent && rule.debuggerSelector == selector &&
			       cssRuleTextForHandle(rule.mediaText).str() == media &&
			       cssRuleTextForHandle(rule.propertyText).str() == property;
		}), list.end());
		// An empty CSS block remains a matched, editable rule. Keep a no-op
		// declaration so its selector/media identity survives the last deletion.
		const bool remains = std::any_of(list.begin(), list.end(), [&](const CssRule &rule) {
			return !rule.userAgent && rule.debuggerSelector == selector && cssRuleTextForHandle(rule.mediaText).str() == media;
		});
		if (!remains) {
			const auto slice = selectorTextWithoutPseudo(selector.c_str(), selector.size());
			list.insert(list.begin() + std::min(owner, static_cast<int>(list.size())),
			    makeCssRule(CssRule::SelectorType::Selector, slice.pseudo,
			        CssText::copy(std::string(slice.data, slice.length)), CssText::copy(std::string()),
			        CssText::copy(std::string()), CssText::copy(media)));
		}
	} else {
		const auto slice = selectorTextWithoutPseudo(selector.c_str(), selector.size());
		auto replacement = makeCssRule(CssRule::SelectorType::Selector, slice.pseudo,
		    CssText::copy(std::string(slice.data, slice.length)), CssText::copy(property),
		    CssText::copy(rewriteCssEnvironment(value)), CssText::copy(media));
		if (found >= 0) list[found] = std::move(replacement);
		else list.insert(list.begin() + owner + 1, std::move(replacement));
	}
	noteStyleRuleRegistrationChanged();
	return true;
}

std::vector<DebuggerCssRule> debuggerMatchedCssRules(int nodeId)
{
	std::vector<DebuggerCssRule> out;
	rebuildRuleIndexIfNeeded();
	const auto &list = rules();
	for (int i = 0; i < static_cast<int>(list.size()); ++i) {
		const auto &rule = list[i];
		if (!ruleMatchesNode(rule, nodeId) || !ruleMediaMatchesIndex(i) || rule.debuggerSelector.empty()) continue;
		out.push_back({rule.debuggerSelector, cssRuleTextForHandle(rule.propertyText).str(),
		               cssRuleTextForHandle(rule.valueText).str(), cssRuleTextForHandle(rule.mediaText).str(), rule.userAgent});
	}
	return out;
}

std::vector<DebuggerCssRule> debuggerCssRules()
{
	std::vector<DebuggerCssRule> out;
	for (const auto &rule : rules()) {
		if (rule.debuggerSelector.empty()) continue;
		out.push_back({rule.debuggerSelector, cssRuleTextForHandle(rule.propertyText).str(),
		    cssRuleTextForHandle(rule.valueText).str(), cssRuleTextForHandle(rule.mediaText).str(), rule.userAgent});
	}
	return out;
}
#endif

}  // namespace gea::embedded::ui
