// SPDX-License-Identifier: Apache-2.0
#include "internal.h"
#include "flex_balance.h"
#include "memory.h"
#include "tree_state.h"
#include "style_values.h"
#include "refresh_perf.h"
#include "style_values.h"

#include "graphics/font.h"

#include <cstdio>
#include <climits>
#include <cstring>
#include <algorithm>
#include <bitset>
#include <cmath>
#include <vector>
#include <memory>
#include <cstdlib>
#include <type_traits>
#include <unordered_map>
#if defined(ESP_PLATFORM)
#include "esp_heap_caps.h"
#endif

namespace gea::embedded::ui {

bool isCollapsedFlexItem(const Node &node)
{
	return node.computedStyle().visibility == 2 && node.parent >= 0 &&
	       !isOutOfFlowPosition(node.computedStyle().position) && Tree::instance().nodes()[node.parent].computedStyle().display == kDisplayFlex;
}

bool isCollapsedFlexSubtree(const Node &node)
{
	const Node *nodes = Tree::instance().nodes();
	for (const Node *current = &node; current; current = current->parent >= 0 ? &nodes[current->parent] : nullptr)
		if (isCollapsedFlexItem(*current)) return true;
	return false;
}

// view.cpp
bool hasAnyRadius(const Node &node);

namespace {

constexpr int kScratchDepth = 16;

#if GEA_EMBEDDED_SHARED_STYLES
// Persistent, cold layout state belongs only to allocated node slots. Pages
// never move: recursive layout may create nodes while holding an entry reference.
// Current/previous geometry and render flags remain embedded in Node.
struct PersistentLayoutState {
	int16_t memo_avail_w = 0, memo_avail_h = 0;
	int16_t static_block_start = 0;
	// Retain the legacy field name: this is now available-box validity only.
	uint8_t memo_pass = 0;
	uint8_t static_block_axis = 0;
};
static_assert(sizeof(PersistentLayoutState) == 8);
constexpr int kLayoutStatePageEntries = 16;
struct LayoutStatePage { PersistentLayoutState entries[kLayoutStatePageEntries]; };
struct LayoutStatePageDeleter {
	void operator()(LayoutStatePage *page) const {
		page->~LayoutStatePage();
		gea::framework::memory::Allocator::free(page);
	}
};
using LayoutStatePageOwner = std::unique_ptr<LayoutStatePage, LayoutStatePageDeleter>;
std::vector<LayoutStatePageOwner> gLayoutStatePages;
std::size_t gLayoutStatePeakBytes = 0;
std::size_t gLayoutStatePeakAllocations = 0;

void ensureLayoutState(int id)
{
	while (gLayoutStatePages.size() <= static_cast<std::size_t>(id / kLayoutStatePageEntries)) {
		const auto oldCapacity = gLayoutStatePages.capacity();
		const auto oldBytes = LayoutEngine::persistentLayoutHeapBytes();
		void *storage = gea::framework::memory::Allocator::allocatePreferSpiram(sizeof(LayoutStatePage));
		if (!storage) std::abort();
#if defined(ESP_PLATFORM)
		const auto pageBytes = heap_caps_get_allocated_size(storage);
#else
		const auto pageBytes = sizeof(LayoutStatePage);
#endif
		LayoutStatePageOwner page(new (storage) LayoutStatePage{});
		gLayoutStatePages.push_back(std::move(page));
		// Include overlapping old/new pointer tables during vector growth.
		std::size_t growingTable = 0;
		if (gLayoutStatePages.capacity() > oldCapacity) {
#if defined(ESP_PLATFORM)
			growingTable = heap_caps_get_allocated_size(gLayoutStatePages.data());
#else
			growingTable = gLayoutStatePages.capacity() * sizeof(LayoutStatePageOwner);
#endif
		}
		const auto peak = oldBytes + pageBytes + growingTable;
		if (peak > gLayoutStatePeakBytes) {
			gLayoutStatePeakBytes = peak;
			gLayoutStatePeakAllocations = gLayoutStatePages.size() + (oldCapacity ? 1 : 0) + (growingTable ? 1 : 0);
		}
	}
}
PersistentLayoutState &layoutState(int id)
{
	return gLayoutStatePages[id / kLayoutStatePageEntries]->entries[id % kLayoutStatePageEntries];
}
#else
void ensureLayoutState(int) {}
LayoutBox &layoutState(int id) { return Tree::instance().nodes()[id].layout; }
#endif

int formattingEdgeNode(const Node *nodes, int id, bool last);

bool isLineBreak(const Node &node)
{
	return node.type == NodeType::View && std::strcmp(tagFromId(node.tag_id), "br") == 0;
}


bool suppressAnonymousWhitespace(const Node *nodes, int parent, int child)
{
	const Node &text = nodes[child];
	if (!isAnonymousTextNode(text)) return false;
	if (text.text.empty()) return true;
	if ((text.computedStyle().white_space != 0 && text.computedStyle().white_space != 1) || text.text.find_first_not_of(" \t\r\n\f") != std::string::npos) return false;
	if (nodes[parent].computedStyle().display == kDisplayFlex || isDisplayGrid(nodes[parent].computedStyle())) return true;
	// Whitespace at a line boundary or between block boxes creates no line.
	// Preserve the text node itself and spaces between inline siblings.
	auto adjacentInline = [&](int sibling, bool forward) {
		while (sibling >= 0 && (isLayoutExcluded(nodes[sibling]) || isOutOfFlowPosition(nodes[sibling].computedStyle().position) ||
		       (isAnonymousTextNode(nodes[sibling]) && (nodes[sibling].computedStyle().white_space == 0 || nodes[sibling].computedStyle().white_space == 1) &&
		        nodes[sibling].text.find_first_not_of(" \t\r\n\f") == std::string::npos)))
			sibling = forward ? nodes[sibling].next_sibling : nodes[sibling].prev_sibling;
		if (sibling >= 0) sibling = formattingEdgeNode(nodes, sibling, !forward);
		return sibling >= 0 && !isLineBreak(nodes[sibling]) && LayoutEngine::isInlineLevelNode(nodes[sibling]);
	};
	return !adjacentInline(text.prev_sibling, false) || !adjacentInline(text.next_sibling, true);
}

// An inline wrapper shares its parent's line. Find a definite line boundary
// through preceding siblings and inline ancestors before measuring its first
// text run; padding does not turn leading collapsible whitespace into content.
bool startsFormattingLine(const Node *nodes, int id)
{
	while (LayoutEngine::isCssInlineLevelBox(nodes[id]) && LayoutEngine::isInlineLevelNode(nodes[id])) {
		for (int sibling = nodes[id].prev_sibling; sibling >= 0; sibling = nodes[sibling].prev_sibling) {
			const Node &previous = nodes[sibling];
			if (isLayoutExcluded(previous) || isOutOfFlowPosition(previous.computedStyle().position) || previous.computedStyle().float_side)
				continue;
			if (isAnonymousTextNode(previous) &&
			    (previous.computedStyle().white_space == 0 || previous.computedStyle().white_space == 1 || previous.computedStyle().white_space == 4) &&
			    previous.text.find_first_not_of(" \t\r\n\f") == std::string::npos) continue;
			const int edge = formattingEdgeNode(nodes, sibling, true);
			if (edge < 0) continue;
			return isLineBreak(nodes[edge]) || !LayoutEngine::isInlineLevelNode(nodes[edge]);
		}
		id = nodes[id].parent;
		if (id < 0) return true;
	}
	return true;
}

struct FlexLine {
	int start = 0;
	int count = 0;
	int mainSize = 0;
	int crossSize = 0;
	int strutSize = 0;
};

// A host that draws an inline paragraph as one native text field (macOS) says
// how tall that field's text is at a content width: its typesetter, not this
// engine's per-word advances, decides where the lines break.
extern "C" __attribute__((weak)) bool gea_host_measure_inline_paragraph(int, int, int *, int *) { return false; }

struct InlineFlowExtent { int width, height; int firstLineHeight = 0; };

struct FirstLineFragmentCandidate {
	int node = -1;
	int x = 0;
	int width = 0;
	int height = 0;
	int itemIndex = -1;
	int trailingSpace = 0;
};

class LayoutScratch {
public:
	static LayoutScratch &instance()
	{
		static LayoutScratch scratch;
		return scratch;
	}

	int enter()
	{
		const int current = depth_;
		depth_++;
		return current;
	}

	void leave()
	{
		if (depth_ > 0) depth_--;
	}

	int *childrenForDepth(int depth)
	{
		if (depth < 0 || depth >= kScratchDepth) return nullptr;
		if (!children_) children_ = static_cast<int *>(allocateOrReport(sizeof(int) * kScratchDepth * kMaxChildren, "children"));
		if (!children_) return nullptr;
		return children_ + depth * kMaxChildren;
	}

	FlexLine *linesForDepth(int depth)
	{
		if (depth < 0 || depth >= kScratchDepth) return nullptr;
		if (!lines_) lines_ = static_cast<FlexLine *>(allocateOrReport(sizeof(FlexLine) * kScratchDepth * kMaxFlexLines, "flex lines"));
		if (!lines_) return nullptr;
		return lines_ + depth * kMaxFlexLines;
	}

	// Parallel to a depth's children slice: the width a zero-basis text item
	// measured before applyFlexBasis zeroed it. Allocated on first use only.
	int16_t *measuredWidthsFor(const int *children)
	{
		if (!children_ || !children) return nullptr;
		if (!measuredWidths_) measuredWidths_ = static_cast<int16_t *>(allocate(sizeof(int16_t) * kScratchDepth * kMaxChildren));
		if (!measuredWidths_) return nullptr;
		return measuredWidths_ + (children - children_);
	}

private:
	static void *allocate(size_t size)
	{
		return gea::framework::memory::Allocator::allocatePreferSpiram(size);
	}

	// Without the children or flex-line scratch a ScratchFrame is invalid and
	// layout returns before placing any child, so nothing below the root is laid
	// out or drawn, with no other sign (a part with no PSRAM and a fragmented
	// heap). Reported once per process.
	static void *allocateOrReport(size_t size, const char *what)
	{
		void *memory = allocate(size);
		static bool reported = false;
		if (!memory && !reported) {
			reported = true;
			std::printf("[layout] scratch: no memory for the %s (%u bytes): children are not laid out or drawn; "
			            "lower GEA_EMBEDDED_MAX_CHILDREN for this target or free heap\n",
			            what, static_cast<unsigned>(size));
			std::fflush(stdout);
		}
		return memory;
	}

	int depth_ = 0;
	int *children_ = nullptr;
	FlexLine *lines_ = nullptr;
	int16_t *measuredWidths_ = nullptr;
};

class ScratchFrame {
public:
	ScratchFrame()
		: scratch_(LayoutScratch::instance()), depth_(scratch_.enter())
	{
		children_ = scratch_.childrenForDepth(depth_);
		lines_ = scratch_.linesForDepth(depth_);
	}

	~ScratchFrame()
	{
		scratch_.leave();
	}

	bool valid() const
	{
		return depth_ >= 0 && depth_ < kScratchDepth && children_ && lines_;
	}

	int *children() const { return children_; }
	FlexLine *lines() const { return lines_; }

private:
	LayoutScratch &scratch_;
	int depth_ = 0;
	int *children_ = nullptr;
	FlexLine *lines_ = nullptr;
};

int resolvePercentSize(int basis, int percent)
{
	const long long numerator = static_cast<long long>(basis) * percent;
	return static_cast<int>((numerator + (numerator >= 0 ? 500 : -500)) / 1000);
}

#if GEA_CSS_WRITING_MODE
// The root of the vertical flow being laid out in its logical frame (see
// VerticalFlow), or -1. Its boxes and styles are logical until it finishes.
int gVerticalFlowRoot = -1;
#endif
// static_block_axis of an out-of-flow box once its vertical flow finished:
// placed against a containing block inside the flow, or, with that block
// outside it, left at its static position for the axes without insets.
constexpr uint8_t kVerticalFlowPlaced = 3, kVerticalFlowStatic = 4;

// Whether `id` is the root of the vertical flow being laid out. It establishes
// a formatting context: its logical frame ends at its edges.
bool verticalFlowRoot(int id)
{
#if GEA_CSS_WRITING_MODE
	return id == gVerticalFlowRoot;
#else
	(void)id;
	return false;
#endif
}

// Set by a block container just before it lays out an in-flow block child
// whose width it assigns afterwards; LayoutEngine::layoutNode consumes it and
// the child's float context then skips measuring its max-content width.
bool gAssignedWidth = false;

// Probe the existing formatting algorithms without rewriting authored style.
// A stack of constraints keeps nested measurements finite and allocates no
// per-node storage; a final phase supplies the selected used border-box size.
#if GEA_CSS_TABLES
// Numbers the open layout pass (LayoutEngine::Pass). A table keeps its column
// measures for the rest of the pass that took them: nothing they depend on
// changes during one.
std::uint32_t gLayoutPassSerial = 0;
bool gLayoutPassOpen = false;
constexpr int kTableColumns = 32;
// Column measures by table for the rest of the pass that took them: a
// parent's second layout of the table, such as the scoped relayout's
// repositioning, measures no cell again.
struct TableMeasures {
	int table = -1;
	std::uint32_t pass = 0;
	int columns = 0;
	bool minimums = false;
	std::int16_t min[kTableColumns], max[kTableColumns];
};
TableMeasures gTableMeasures[4];
int gTableMeasuresNext = 0;
#endif
struct IntrinsicSizeScope;
IntrinsicSizeScope *gIntrinsicSizeScope = nullptr;
struct IntrinsicSizeScope {
	const Node &node;
	bool horizontal;
	int constraint; // 1=min-content, 2=max-content, 0=final used size
	int borderSize = 0;
	IntrinsicSizeScope *previous;
	IntrinsicSizeScope(const Node &n, int mode, bool axis = true) : node(n), horizontal(axis), constraint(mode), previous(gIntrinsicSizeScope) { gIntrinsicSizeScope = this; }
	~IntrinsicSizeScope() { gIntrinsicSizeScope = previous; }
};
IntrinsicSizeScope *intrinsicSizeScope(const Node &node, bool horizontal)
{
	for (auto *scope = gIntrinsicSizeScope; scope; scope = scope->previous)
		if (&scope->node == &node && scope->horizontal == horizontal) return scope;
	return nullptr;
}
int intrinsicSizeConstraint(const Node &node, bool horizontal)
{
	if (!gIntrinsicSizeScope) return 0;
	const Node *current = &node;
	for (;;) {
		if (auto *scope = intrinsicSizeScope(*current, horizontal)) return scope->constraint;
#if GEA_CSS_WRITING_MODE
		// Probes outside a vertical flow measure physical axes.
		if (current - Tree::instance().nodes() == gVerticalFlowRoot) return 0;
#endif
		const int expression = horizontal ? current->computedStyle().width_expression : current->computedStyle().height_expression;
		if (current->parent < 0 || (horizontal ? current->computedStyle().width : current->computedStyle().height) != kUnset ||
		    (expression >= 0 && !layoutSizeExpressionUsesPercentage(
		        static_cast<int>(current - Tree::instance().nodes()), expression))) return 0;
		current = &Tree::instance().nodes()[current->parent];
	}
}
int intrinsicWidthConstraint(const Node &node) { return intrinsicSizeConstraint(node, true); }
// The flex basis replaces the preferred main size for item measurement without
// changing authored style. An unresolved percentage measures content, even when
// the item also has a preferred width/height.
struct FlexBasisScope;
FlexBasisScope *gFlexBasisScope = nullptr;
struct FlexBasisScope {
	const Node &node;
	bool horizontal;
	int value;
	FlexBasisScope *previous;
	FlexBasisScope(const Node &n, bool h, int v) : node(n), horizontal(h), value(v), previous(gFlexBasisScope) { gFlexBasisScope = this; }
	~FlexBasisScope() { gFlexBasisScope = previous; }
};
const FlexBasisScope *flexBasisScope(const Node &node, bool horizontal)
{
	for (auto *scope = gFlexBasisScope; scope; scope = scope->previous)
		if (&scope->node == &node && scope->horizontal == horizontal) return scope;
	return nullptr;
}
bool hasFlexBasis(const Node &node)
{
	return node.computedStyle().flex_basis != kUnset || rstyle(node.computedStyle()).flex_basis_expression >= 0;
}

// CSS 2 10.3.7/10.6.4: an out-of-flow box with both insets on an axis and an
// auto size there takes its used size from the containing block. That size is
// definite before the box's content is laid out, so size the box up front:
// shrinking it to its content and stretching it afterwards laid every
// positioned descendant out against the content-sized box and then again
// against the stretched one -- twice per nesting level of `inset: 0` panels.
bool insetStretched(const Node &node, bool horizontal);
int insetStretchedBorderSize(const Node &node, bool horizontal, int basis);

bool hasExplicitWidth(const Node &node)
{
	if (const auto *basis = flexBasisScope(node, true)) return basis->value != kUnset;
	if (const auto *scope = intrinsicSizeScope(node, true); scope && scope->constraint == 0) return true;
	if (isIntrinsicSizeExpression(node.computedStyle().width_expression)) {
		const auto *scope = intrinsicSizeScope(node, true);
		return scope && scope->constraint == 0;
	}
	if (node.computedStyle().width != kUnset) return true;
	if (insetStretched(node, true)) return true;
	if (intrinsicWidthConstraint(node)) return false;
	return node.computedStyle().width_expression >= 0 || node.computedStyle().width_percent != kUnset;
}

int clampLayoutSize(const Node &node, int size, bool horizontal)
{
	const auto *scope = intrinsicSizeScope(node, horizontal);
	// The property's intrinsic size is measured first; its author's min/max
	// constraints apply to the final used size, after resolving box edges.
	if (scope && scope->constraint) return std::max(boxInsets(node.computedStyle(), horizontal), size);
	return clampBorderBoxSize(node.computedStyle(), size, horizontal);
}

int16_t clampInt16(int value)
{
	if (value > 32767) return 32767;
	if (value < -32768) return -32768;
	return static_cast<int16_t>(value);
}

bool percentageHeightDependsOnIntrinsicSize(const Node &node)
{
	if (isOutOfFlowPosition(node.computedStyle().position)) return false;
	const Node *current = &node;
	while (current->parent >= 0) {
#if GEA_CSS_WRITING_MODE
		// A vertical flow's root stands at the top of its logical frame.
		if (current - Tree::instance().nodes() == gVerticalFlowRoot) return false;
#endif
		const Node &parent = Tree::instance().nodes()[current->parent];
		if (isIntrinsicSizeExpression(parent.computedStyle().height_expression)) return true;
		if (parent.computedStyle().height != kUnset || isOutOfFlowPosition(parent.computedStyle().position)) return false;
		if (parent.computedStyle().height_expression >= 0 &&
		    !layoutSizeExpressionUsesPercentage(current->parent, parent.computedStyle().height_expression)) return false;
		current = &parent;
	}
	return false;
}

bool hasExplicitHeight(const Node &node)
{
	if (const auto *basis = flexBasisScope(node, false)) return basis->value != kUnset;
	if (const auto *scope = intrinsicSizeScope(node, false); scope && scope->constraint == 0) return true;
	if (node.computedStyle().height != kUnset) return true;
	if (insetStretched(node, false)) return true;
	if (intrinsicSizeConstraint(node, false)) return false;
	if (node.computedStyle().height_expression < 0 && node.computedStyle().height_percent == kUnset) return false;
	if (!percentageHeightDependsOnIntrinsicSize(node)) return true;
	return node.computedStyle().height_percent == kUnset &&
	       !layoutSizeExpressionUsesPercentage(static_cast<int>(&node - Tree::instance().nodes()), node.computedStyle().height_expression);
}

// Line clamping (CSS Overflow 4). A block container with continue: collapse
// hides everything after its clamp point, which follows its max-lines'th line
// or, without max-lines, the last content that fits its used height. Lines of
// inline wrappers and plain block descendants count; independent formatting
// contexts are single units. Child coordinates are still parent-relative.
int writingMode(const Node &node);
bool emptyInlineBox(const Node &node);
bool contentlessInlineBox(const Node &node);
int containingBlockForAbsoluteNode(int node, int root, Node *nodes);

struct LineClampWalk {
	Node *nodes;
	int maxLines;
	// The used height limits the lines kept too: line-clamp: auto, alone or
	// after a line count.
	bool byHeight;
	int limit;
	int lines = 0;
	int lastLineTop = INT_MIN;
	int keptBottom = 0;
	// The text run whose line is the last one kept; -1 when that is an atomic box.
	int lastRun = -1;
	// Lines and boxes kept so far.
	int kept = 0;
	bool clamped = false;
	// The blocks the walk is inside, innermost last. Clamping removes the rest
	// of their content, so each still ends with its bottom border and padding,
	// its min-height and its bottom margin. Content overflowing a block does not
	// extend it: a break inside it ends its fragment by its own bottom.
	// keptEnd: where its border box ends after the content kept so far.
	struct OpenBlock { int top, inset, minHeight, margin, height, keptEnd; };
	std::vector<OpenBlock> open;
	// Inline boxes the clamp point falls inside, innermost first.
	std::vector<int> cutInlines;
	// Blocks the clamp point falls inside, innermost first, with the border-box
	// height their kept content ends at.
	struct ClampedBlock { int id, height; };
	std::vector<ClampedBlock> clampedBlocks;
	// Where the container's content ends when clamped after content ending at
	// `bottom` with bottom margin `margin`. Margins collapse outwards through
	// blocks without bottom border, padding or min-height (CSS 2.2 8.3.1); the
	// container is a BFC root, so the outermost margin stays inside it.
	template <bool Keep = false>
	int endAfter(int bottom, int margin)
	{
		for (auto it = open.rbegin(); it != open.rend(); ++it) {
			if (it->inset > 0 || it->minHeight > 0) { bottom += margin; margin = 0; }
			bottom = std::max(std::min(bottom + it->inset, it->top + it->height), it->top + it->minHeight);
			if constexpr (Keep) it->keptEnd = std::max(it->keptEnd, bottom);
			margin = std::max(margin, it->margin);
		}
		return bottom + margin;
	}
	// Keeps content ending there: endAfter, recording each open block's end.
	void keep(int bottom, int margin) { keptBottom = std::max(keptBottom, endAfter<true>(bottom, margin)); }
};

#if GEA_CSS_LINE_CLAMP
void hideAfterLineClamp(Node *nodes, int id)
{
	// An abspos after the clamp point stays, with its contents, while its
	// containing block precedes or contains that point (is not hidden).
	if (isOutOfFlowPosition(nodes[id].computedStyle().position)) {
		const int containing = containingBlockForAbsoluteNode(id, -1, nodes);
		if (containing < 0 || !(nodes[containing].layout.line_clamp_hidden & 1)) return;
	}
	nodes[id].layout.line_clamp_hidden = 1;
	for (int c = nodes[id].first_child; c >= 0; c = nodes[c].next_sibling) hideAfterLineClamp(nodes, c);
}
#endif

// line-clamp applies to block containers, never to inline boxes, flex or
// grid containers, or multicol containers. Folds to false without the family.
bool clampsLines(const Node &node)
{
	const int flags = rstyle(node.computedStyle()).line_clamp_flags;
	return GEA_CSS_LINE_CLAMP && (flags & 1) && !(flags & 12) && node.type == NodeType::View && node.computedStyle().display == kDisplayBlock &&
	       !(LayoutEngine::isCssInlineLevelBox(node) && LayoutEngine::isInlineLevelNode(node));
}

#if GEA_CSS_FIRST_LINE
bool flowOpensBlock(const Node *nodes, int parent, int child);

// The block whose ::first-line styles reach the inline flow of `id`: its own,
// or an ancestor's through inline boxes and first in-flow block children.
// text: text styles (FirstLineText) rather than a background.
int firstLineOwner(const Node *nodes, int id, bool text)
{
	for (int ancestor = id; ancestor >= 0; ancestor = nodes[ancestor].parent) {
		const NodeRareData *rare = rareDataFor(ancestor);
		if (rare && (text ? rare->firstLineText.any() : rare->firstLineBackground.hasColor)) return ancestor;
		// Inline boxes carry the rule down their descendants. A block child
		// carries it only when it is the first in-flow formatted child of its
		// parent; following block siblings start after the owner's first line.
		if (!LayoutEngine::isCssInlineLevelBox(nodes[ancestor])) {
			if (isOutOfFlowPosition(nodes[ancestor].computedStyle().position) || nodes[ancestor].computedStyle().float_side) return -1;
			const int parent = nodes[ancestor].parent;
			if (parent < 0) return -1;
			if (nodes[parent].computedStyle().display == kDisplayFlex || isDisplayGrid(nodes[parent].computedStyle())) return -1;
			if (!flowOpensBlock(nodes, parent, ancestor)) return -1;
		}
	}
	return -1;
}

// Whether `child` is the first in-flow formatted child of `parent`.
bool flowOpensBlock(const Node *nodes, int parent, int child)
{
	for (int sibling = nodes[parent].first_child; sibling >= 0 && sibling != child; sibling = nodes[sibling].next_sibling)
		if (!isLayoutExcluded(nodes[sibling]) && !isOutOfFlowPosition(nodes[sibling].computedStyle().position) &&
		    !nodes[sibling].computedStyle().float_side && !suppressAnonymousWhitespace(nodes, parent, sibling)) return false;
	return true;
}

// Lays a text run out in its block's ::first-line text styles; the styles
// the cascade gave it are kept to put back (restoreFirstLineRun).
void applyFirstLineRun(Node *nodes, int id, const FirstLineText &text)
{
	ComputedStyle &style = nodes[id].mutableStyle();
	FirstLineSaved &saved = ensureRareData(id).firstLineSaved;
	if (!saved.active) {
		saved.active = true;
		saved.color = style.text_color;
		saved.alpha = style.text_alpha;
		saved.fontSize = style.font_size;
		saved.fontWeight = style.font_weight;
		saved.lineHeight = style.line_height;
	}
	if (text.hasColor) {
		style.text_color = text.color;
#if GEA_CSS_TEXT_ALPHA
		style.text_alpha = text.alpha;
#endif
	}
	if (text.fontSize > 0) {
		style.font_size = static_cast<decltype(style.font_size)>(text.fontSize);
#if GEA_CSS_LINE_HEIGHT && GEA_CSS_LINE_HEIGHT_MULTIPLIER
		// A number line-height follows the font size.
		if (style.line_height_multiplier >= 0) {
			float multiplier;
			std::memcpy(&multiplier, &style.line_height_multiplier, sizeof multiplier);
			style.line_height = static_cast<decltype(style.line_height)>(storedLineHeight(static_cast<int>(std::lround(multiplier * text.fontSize))));
		}
#endif
	}
#if GEA_CSS_FONT_WEIGHT
	if (text.fontWeight > 0) style.font_weight = text.fontWeight;
#endif
}

void restoreFirstLineRun(Node *nodes, int id)
{
	NodeRareData *rare = rareDataFor(id);
	if (!rare || !rare->firstLineSaved.active) return;
	const FirstLineSaved saved = rare->firstLineSaved;
	rare->firstLineSaved = FirstLineSaved{};
	ComputedStyle &style = nodes[id].mutableStyle();
	style.text_color = saved.color;
#if GEA_CSS_TEXT_ALPHA
	style.text_alpha = saved.alpha;
#endif
	style.font_size = static_cast<decltype(style.font_size)>(saved.fontSize);
#if GEA_CSS_FONT_WEIGHT
	style.font_weight = static_cast<decltype(style.font_weight)>(saved.fontWeight);
#endif
#if GEA_CSS_LINE_HEIGHT
	style.line_height = static_cast<decltype(style.line_height)>(saved.lineHeight);
#endif
}
#endif

// A block the clamp walk descends into: its lines are the clamp container's.
bool lineClampEnters(const Node *nodes, int parent, int id)
{
	const Node &child = nodes[id];
	return child.computedStyle().display == kDisplayBlock && !overflowEstablishesContext(child.computedStyle()) &&
	       !isFlowRoot(child.computedStyle()) && child.computedStyle().align_content == 0 && !clampsLines(child) &&
	       writingMode(child) == writingMode(nodes[parent]);
}

#if GEA_CSS_LINE_CLAMP
// text-wrap: balance under line-clamp (css-overflow-4): the clamp point is
// found on unbalanced lines, then only the lines before it are balanced, and
// the clamp is found again. Per balanced flow: the first item at or after the
// clamp point (-1: none), and whether the clamp point falls inside it. Lines
// are only cut between items, so a clamp point inside one keeps the decision
// the flow was laid out with, and found first leaves the flow unbalanced.
struct ClampBalance { int boundary = -1; bool partial = false; };
std::unordered_map<int, ClampBalance> gClampBalance;

// Whether the lines `id` lays out belong to a clamp container's walk.
bool underLineClamp(const Node *nodes, int id)
{
	for (int n = id; n >= 0; n = nodes[n].parent) {
		if (clampsLines(nodes[n])) return true;
		if (nodes[n].parent < 0 || !lineClampEnters(nodes, nodes[n].parent, n)) return false;
	}
	return false;
}

bool hidesAfterClamp(const Node *nodes, int id)
{
	if (nodes[id].layout.line_clamp_hidden & 1) return true;
	for (int c = nodes[id].first_child; c >= 0; c = nodes[c].next_sibling)
		if (hidesAfterClamp(nodes, c)) return true;
	return false;
}

// Records where the clamp point now falls in each balanced flow the walk of
// `container` enters. Returns whether any changed: they need laying out again.
bool recordClampBalance(Node *nodes, int container, int flow, LayoutEngine &engine)
{
	bool changed = false;
	// Inline boxes take their lines from the flow around them.
	const bool inlineBox = LayoutEngine::isCssInlineLevelBox(nodes[flow]) && LayoutEngine::isInlineLevelNode(nodes[flow]);
	{
		ClampBalance next;
		if (nodes[flow].computedStyle().text_wrap_style == 1 && !inlineBox) {
			for (int c = nodes[flow].first_child; c >= 0; c = nodes[c].next_sibling) {
				if (nodes[c].layout.line_clamp_hidden & 1) { next.boundary = c; break; }
				if (nodes[c].layout.line_clamp_lines > 0 || hidesAfterClamp(nodes, c)) { next.boundary = c; next.partial = true; break; }
			}
			const auto found = gClampBalance.find(flow);
			if (found == gClampBalance.end() ? true : !next.partial && (found->second.boundary != next.boundary || found->second.partial)) {
				gClampBalance[flow] = next;
				for (int n = flow; n >= 0; n = nodes[n].parent) {
					engine.invalidateMemo(n);
					if (n == container) break;
				}
				changed = true;
			}
		}
	}
	for (int c = nodes[flow].first_child; c >= 0; c = nodes[c].next_sibling)
		if (nodes[c].first_child >= 0 && lineClampEnters(nodes, flow, c) && recordClampBalance(nodes, container, c, engine)) changed = true;
	return changed;
}

void forgetClampBalance(const Node *nodes, int flow)
{
	gClampBalance.erase(flow);
	for (int c = nodes[flow].first_child; c >= 0; c = nodes[c].next_sibling)
		if (nodes[c].first_child >= 0 && lineClampEnters(nodes, flow, c)) forgetClampBalance(nodes, c);
}

// Marks the fragment applyLineClamp gives an inline box it cuts.
constexpr std::uint8_t kLineClampPart = 16;

// A nested clamp container keeps the state inside it for its own layout.
void clearLineClamp(Node *nodes, int id)
{
	for (int c = nodes[id].first_child; c >= 0; c = nodes[c].next_sibling) {
		nodes[c].layout.line_clamp_hidden = 0;
		nodes[c].layout.line_clamp_lines = 0;
		if (NodeRareData *rare = rareDataFor(c); rare && rare->inlineParts.size() == 1 && (rare->inlineParts[0].sides & kLineClampPart))
			rare->inlineParts.clear();
		if (!clampsLines(nodes[c])) clearLineClamp(nodes, c);
	}
}

// A block the clamp point falls inside ends with its kept content
// (css-overflow-4 line-clamp), so its border box paints `height` px tall; an
// authored height stays, like the clamp container's own.
// Layout keeps the full height for the layout memo; clearLineClamp drops the
// fragment. Only a box recordInlineParts paints as recordBox would (background
// colour, solid square borders) takes one, and a box painting nothing needs none.
void clampBlockFragment(Node *nodes, int id, int height)
{
	const Node &box = nodes[id];
	if (height <= 0 || height >= box.layout.height) return;
	const ComputedStyle &style = box.computedStyle();
	if (!(style.has_bg && style.bg_alpha > 0) && !hasAnyBorder(style)) return;
	if (hasExplicitHeight(box)) return;
	const RareStyle &rare = rstyle(style);
	if (hasAnyRadius(box) || styleHasBackgroundImage(style) || hasBorderRelief(style) || rare.bg_image_layer_count > 1 ||
	    StyleValues::backgroundClip(style, rare.bg_image_layer_count - 1) != 0 || rare.box_shadow_alpha || rare.border_image_source) return;
	if (const NodeRareData *data = rareDataFor(id); data && !data->inlineParts.empty()) return;
	ensureRareData(id).inlineParts = {InlinePart{0, 0, static_cast<std::int16_t>(std::min(box.layout.width, 32767)), static_cast<std::int16_t>(height),
	                                             static_cast<std::uint8_t>(15 | kLineClampPart)}};
}

void walkLineClamp(LineClampWalk &walk, int parent, int originY)
{
	Node *nodes = walk.nodes;
	for (int id = nodes[parent].first_child; id >= 0; id = nodes[id].next_sibling) {
		Node &child = nodes[id];
		if (walk.clamped) {
			hideAfterLineClamp(nodes, id);
			continue;
		}
		if (isDisplayNone(child.computedStyle()) || isOutOfFlowPosition(child.computedStyle().position) || child.computedStyle().float_side ||
		    isLineBreak(child) || suppressAnonymousWhitespace(nodes, parent, id)) continue;
		const bool inlineWrapper = LayoutEngine::isCssInlineLevelBox(child) && LayoutEngine::isInlineLevelNode(child);
		// Phantom line content (collapsible spaces, empty inline boxes) is
		// treated as not existing, so it neither counts as a line nor clamps.
		const bool collapsible = child.computedStyle().white_space == 0 || child.computedStyle().white_space == 1 || child.computedStyle().white_space == 4;
		if (child.type == NodeType::Text ? collapsible && child.text.find_first_not_of(" \t\r\n\f") == std::string::npos
		                                 : inlineWrapper && child.first_child < 0 && emptyInlineBox(child)) continue;
		const int top = originY + child.layout.y;
		// An empty block's margins collapse through it; with clearance the
		// collapsed margin sits above its border edge (CSS 2.2 8.3.1).
		auto bottomMargin = [&](bool empty) {
			if (inlineWrapper) return 0;
			return empty && child.layout.height == 0 ? std::max(0, child.computedStyle().margin[2] - child.computedStyle().margin[0]) : int(child.computedStyle().margin[2]);
		};
		if (child.type == NodeType::Text) {
			const int advance = TextRenderer::measureHeight("X", child.computedStyle().font_id, child.computedStyle().font_size, 0, child.computedStyle().line_height);
			const NodeRareData *rare = rareDataFor(id);
			const int wrapDrop = rare ? rare->wrapDrop : 0, drop = rare ? rare->lastLineDrop : 0;
			const int inner = child.layout.height - boxInsets(child.computedStyle(), false) - wrapDrop - drop;
			const int count = advance > 0 ? std::max(1, (inner + advance - 1) / advance) : 1;
			for (int line = 0; line < count; ++line) {
				const int lineTop = top + boxInset(child.computedStyle(), 0) + line * advance +
				                    (line > 0 ? wrapDrop : 0) + (line > 0 && line == count - 1 ? drop : 0);
				const bool newLine = lineTop > walk.lastLineTop;
				const int end = walk.endAfter(lineTop + advance, 0);
				if ((walk.maxLines && newLine && walk.lines >= walk.maxLines) || (walk.byHeight && end > walk.limit)) {
					walk.clamped = true;
					if (line == 0) hideAfterLineClamp(nodes, id);
					else child.layout.line_clamp_lines = static_cast<int16_t>(line);
					break;
				}
				if (newLine) {
					++walk.lines;
					walk.lastLineTop = lineTop;
				}
				walk.keep(lineTop + advance, 0);
				walk.lastRun = id;
				++walk.kept;
			}
			continue;
		}
		const bool plainBlock = lineClampEnters(nodes, parent, id);
		if (child.first_child >= 0 && (inlineWrapper || plainBlock)) {
			// A block between the last line box and the clamp point takes the
			// ellipsis away from that line; its own lines may take it instead.
			const int lastRun = walk.lastRun;
			if (!inlineWrapper) walk.lastRun = -1;
			const int kept = walk.kept;
			if (!inlineWrapper) {
				// An authored height stays when the clamp point falls inside the
				// block, like its min-height: the fragment ends at its own bottom.
				const int minHeight = hasExplicitHeight(child) ? child.layout.height
				    : child.computedStyle().min_height > 0 ? contentSizeToBorderSize(child.computedStyle(), child.computedStyle().min_height, false) : 0;
				walk.open.push_back({top, boxInset(child.computedStyle(), 2), minHeight, child.computedStyle().margin[2], child.layout.height, top});
			}
			walkLineClamp(walk, id, top);
			if (!inlineWrapper) {
				if (walk.clamped && walk.kept != kept) {
					const int height = std::min(walk.open.back().keptEnd - top, child.layout.height);
					walk.clampedBlocks.push_back({id, height});
					clampBlockFragment(nodes, id, height);
				}
				walk.open.pop_back();
			}
			if (inlineWrapper && walk.clamped && walk.kept != kept) walk.cutInlines.push_back(id);
			// A box whose first content already follows the clamp point is
			// hidden whole, backgrounds and borders included. It is not between
			// the last line and the clamp point, so that line keeps the ellipsis.
			if (walk.clamped && walk.kept == kept) {
				hideAfterLineClamp(nodes, id);
				walk.lastRun = lastRun;
			}
			if (!walk.clamped) {
				if (!inlineWrapper) walk.keep(top + child.layout.height, bottomMargin(walk.kept == kept));
				++walk.kept;
			}
			continue;
		}
		const int end = walk.endAfter(top + child.layout.height, bottomMargin(child.first_child < 0));
		if ((walk.maxLines && walk.lines >= walk.maxLines) || (walk.byHeight && end > walk.limit)) {
			walk.clamped = true;
			hideAfterLineClamp(nodes, id);
			continue;
		}
		walk.keep(top + child.layout.height, bottomMargin(child.first_child < 0));
		walk.lastRun = -1;
		++walk.kept;
	}
}

// When the block ellipsis takes the whole last kept line of `run` (the run's
// first word there does not fit beside it: text.cpp ellipsizedLine), that
// line holds only the ellipsis, in the root inline box's style: it is no
// taller than the clamp container's strut. Returns how much shorter it gets.
int ellipsisEmptiedLineDrop(Node *nodes, int container, int runId)
{
	const Node &run = nodes[runId];
	const ComputedStyle &style = run.computedStyle();
	const int advance = TextRenderer::measureHeight("X", style.font_id, style.font_size, 0, style.line_height);
	if (advance <= 0) return 0;
	const NodeRareData *runRare = rareDataFor(runId);
	const int inner = run.layout.height - boxInsets(style, false) - (runRare ? runRare->wrapDrop + runRare->lastLineDrop : 0);
	const int lines = run.layout.line_clamp_lines > 0 ? run.layout.line_clamp_lines : std::max(1, (inner + advance - 1) / advance);
	// The run's text origin and the container's content end, in the
	// container's coordinates (still parent-relative during layout).
	int x = boxInset(style, 3);
	int root = -1;
	for (int n = runId; n >= 0 && n != container; n = nodes[n].parent) {
		x += nodes[n].layout.x;
		if (root < 0 && n != runId && !(LayoutEngine::isCssInlineLevelBox(nodes[n]) && LayoutEngine::isInlineLevelNode(nodes[n]))) root = n;
	}
	const Node &box = nodes[container];
	const int contentWidth = run.layout.width - boxInsets(style, true);
	const int budget = box.layout.width - boxInset(box.computedStyle(), 1) - x - (lines == 1 ? run.layout.inline_indent : 0);
	const int word = TextRenderer::lineFirstWordWidth(run, lines - 1, contentWidth - run.layout.inline_indent, contentWidth);
	const ComputedStyle &rootStyle = nodes[root >= 0 ? root : container].computedStyle();
	const int reserve = TextRenderer::measureWidth("\xE2\x80\xA6", rootStyle.font_id, rootStyle.font_size);
	if (word < 0 || word + reserve <= budget) return 0;
	const auto strut = TextRenderer::inlineFontMetrics(rootStyle);
	return std::max(0, advance - (strut.strutAscent + strut.strutDescent));
}

// When the block ellipsis empties the last kept line's final inline box (its
// run's only word gives way to the ellipsis), that box holds nothing on the
// line any more: it is hidden, the items before it on the line rise to the
// line's top, as they would without the taller box, and the ellipsis follows
// the text before it instead. Returns the run that takes the ellipsis, or -1
// when the line has no such text.
int handEmptiedLineEllipsis(Node *nodes, int container, int runId)
{
	const Node &run = nodes[runId];
	if (run.layout.line_clamp_lines > 1) return -1;
	int item = runId;
	while (nodes[item].parent >= 0 && nodes[item].parent != container) {
		const int box = nodes[item].parent;
		if (!(LayoutEngine::isCssInlineLevelBox(nodes[box]) && LayoutEngine::isInlineLevelNode(nodes[box]))) return -1;
		for (int c = nodes[box].first_child; c >= 0; c = nodes[c].next_sibling)
			if (c != item && !isDisplayNone(nodes[c].computedStyle()) && (nodes[c].type != NodeType::Text ||
			    nodes[c].text.find_first_not_of(" \t\r\n\f") != std::string::npos)) return -1;
		item = box;
	}
	if (item == runId || nodes[item].parent != container) return -1;
	const int top = nodes[item].layout.y, bottom = top + nodes[item].layout.height;
	int previous = -1, lineTop = bottom;
	for (int c = nodes[container].first_child; c >= 0 && c != item; c = nodes[c].next_sibling) {
		const Node &other = nodes[c];
		if ((other.layout.line_clamp_hidden & 1) || isDisplayNone(other.computedStyle()) ||
		    isOutOfFlowPosition(other.computedStyle().position) || other.computedStyle().float_side) continue;
		if (other.layout.y >= bottom || other.layout.y + other.layout.height <= top) continue;
		if (other.type != NodeType::Text || other.layout.height > bottom - top) return -1;
		previous = c;
		lineTop = std::min(lineTop, static_cast<int>(other.layout.y));
	}
	if (previous < 0) return -1;
	const int rise = lineTop - top;
	hideAfterLineClamp(nodes, item);
	for (int c = nodes[container].first_child; c >= 0; c = nodes[c].next_sibling) {
		Node &other = nodes[c];
		if (c == item || (other.layout.line_clamp_hidden & 1) || isOutOfFlowPosition(other.computedStyle().position)) continue;
		if (other.layout.y >= top && other.layout.y < bottom) other.layout.y = clampInt16(other.layout.y - rise);
	}
	return previous;
}

// The block ellipsis is part of the last kept line, so a centred or end-
// aligned line makes room for it: the line's items move back by the
// ellipsis width (half of it when centred). Only a line of single-line items
// directly in the clamp container moves as a whole.
void alignEllipsisLine(Node *nodes, int container, int runId)
{
	const int align = LayoutEngine::physicalTextAlign(nodes[container]);
	if (align != 1 && align != 2) return;
	const Node &run = nodes[runId];
	const ComputedStyle &style = run.computedStyle();
	const int advance = TextRenderer::measureHeight("X", style.font_id, style.font_size, 0, style.line_height);
	if (advance <= 0 || run.layout.height - boxInsets(style, false) > advance || run.layout.line_clamp_lines > 1) return;
	int child = runId, y = 0;
	while (nodes[child].parent >= 0 && nodes[child].parent != container) child = nodes[child].parent;
	if (nodes[child].parent != container) return;
	y = nodes[child].layout.y;
	const int bottom = y + nodes[child].layout.height;
	const ComputedStyle &rootStyle = nodes[container].computedStyle();
	const int reserve = TextRenderer::measureWidth("\xE2\x80\xA6", rootStyle.font_id, rootStyle.font_size);
	const int shift = align == 2 ? reserve : reserve / 2;
	if (shift <= 0) return;
	for (int c = nodes[container].first_child; c >= 0; c = nodes[c].next_sibling) {
		Node &item = nodes[c];
		if ((item.layout.line_clamp_hidden & 1) || isDisplayNone(item.computedStyle()) || isOutOfFlowPosition(item.computedStyle().position) ||
		    item.computedStyle().float_side) continue;
		if (!(LayoutEngine::isCssInlineLevelBox(item) && LayoutEngine::isInlineLevelNode(item))) continue;
		if (item.layout.y < bottom && item.layout.y + item.layout.height > y && item.layout.height <= bottom - y) item.layout.x = clampInt16(item.layout.x - shift);
	}
}

void applyLineClamp(int id)
{
	Node *nodes = Tree::instance().nodes();
	Node &node = nodes[id];
	clearLineClamp(nodes, id);
	const int maxLines = rstyle(node.computedStyle()).max_lines;
	LineClampWalk walk{nodes, maxLines, !maxLines || (rstyle(node.computedStyle()).line_clamp_flags & 128), node.layout.height - boxInset(node.computedStyle(), 2)};
	walk.keptBottom = boxInset(node.computedStyle(), 0);
	walkLineClamp(walk, id, 0);
	// An inline box the clamp point cuts paints only the fragment before it,
	// open at its end: its end border and padding do not continue past the
	// clamp point (css-overflow-4 block-ellipsis).
	for (const int cut : walk.cutInlines) {
		Node &box = nodes[cut];
		if (const NodeRareData *rare = rareDataFor(cut); rare && !rare->inlineParts.empty()) continue;
		const ComputedStyle &boxStyle = box.computedStyle();
		int right = boxInset(boxStyle, 3), bottom = boxInset(boxStyle, 0);
		for (int c = box.first_child; c >= 0; c = nodes[c].next_sibling) {
			const Node &child = nodes[c];
			const ComputedStyle &style = child.computedStyle();
			if ((child.layout.line_clamp_hidden & 1) || isDisplayNone(style) || isOutOfFlowPosition(style.position)) continue;
			if (child.type != NodeType::Text) {
				// A block inside the box that the clamp point cuts ends at its kept content.
				int height = child.layout.height;
				for (const auto &block : walk.clampedBlocks)
					if (block.id == c) height = block.height;
				right = std::max(right, child.layout.x + child.layout.width);
				bottom = std::max(bottom, child.layout.y + height);
				continue;
			}
			if (child.text.find_first_not_of(" \t\r\n\f") == std::string::npos) continue;
			const int inner = child.layout.width - boxInsets(style, true);
			const InlineFlowMeasure m = TextRenderer::measureInlineFlow(child, inner, inner, true);
			const int lines = child.layout.line_clamp_lines ? child.layout.line_clamp_lines : std::max(1, m.lineCount);
			const int width = lines == 1 ? m.firstLineWidth + m.firstLineIndentAdjust - m.firstLineTrailingSpace : m.maxLineWidth;
			right = std::max(right, child.layout.x + boxInset(style, 3) + width);
			bottom = std::max(bottom, child.layout.y + boxInset(style, 0) + lines * m.lineAdvance);
		}
		const int height = bottom + boxInset(boxStyle, 2);
		ensureRareData(cut).inlineParts = {InlinePart{0, 0, static_cast<std::int16_t>(right), static_cast<std::int16_t>(height),
		                                              static_cast<std::uint8_t>(1 | 4 | 8 | kLineClampPart)}};
		int top = box.layout.y;
		for (int a = box.parent; a >= 0 && a != id; a = nodes[a].parent) top += nodes[a].layout.y;
		walk.keptBottom = std::max(walk.keptBottom, top + height);
	}
	// The block ellipsis ends the last line before the clamp point.
	if (walk.clamped && (rstyle(node.computedStyle()).line_clamp_flags & 2) && walk.lastRun >= 0) {
		int run = walk.lastRun;
		if (const int drop = ellipsisEmptiedLineDrop(nodes, id, run); drop > 0) {
			walk.keptBottom -= drop;
			if (const int previous = handEmptiedLineEllipsis(nodes, id, run); previous >= 0) run = previous;
		}
		nodes[run].layout.line_clamp_hidden |= 2;
		alignEllipsisLine(nodes, id, run);
	}
	if (!walk.clamped || hasExplicitHeight(node)) return;
	const int height = clampBorderBoxSize(node.computedStyle(), walk.keptBottom + boxInset(node.computedStyle(), 2), false);
	if (height < node.layout.height) node.layout.height = clampLayoutExtent(height);
}
#endif

int resolvedStyleWidth(const Node &node, int basis)
{
	if (const auto *scope = flexBasisScope(node, true)) return scope->value == kUnset ? basis : scope->value;
	if (const auto *scope = intrinsicSizeScope(node, true); scope && scope->constraint == 0)
		return std::max(0, scope->borderSize - (node.computedStyle().box_sizing == 0 ? boxInsets(node.computedStyle(), true) : 0));
	if (!hasExplicitWidth(node)) return basis;
	if (insetStretched(node, true))
		return insetStretchedBorderSize(node, true, basis) - (node.computedStyle().box_sizing == 0 ? boxInsets(node.computedStyle(), true) : 0);
	if (node.computedStyle().width_expression >= 0) return resolveLayoutSizeExpression(static_cast<int>(&node - Tree::instance().nodes()), node.computedStyle().width_expression, true);
	if (node.computedStyle().width != kUnset) return node.computedStyle().width;
	if (node.computedStyle().width_percent != kUnset) return resolvePercentSize(basis, node.computedStyle().width_percent);
	return basis;
}

int resolvedStyleHeight(const Node &node, int basis)
{
	if (const auto *scope = flexBasisScope(node, false)) return scope->value == kUnset ? basis : scope->value;
	if (const auto *scope = intrinsicSizeScope(node, false); scope && scope->constraint == 0)
		return std::max(0, scope->borderSize - (node.computedStyle().box_sizing == 0 ? boxInsets(node.computedStyle(), false) : 0));
	if (!hasExplicitHeight(node)) return basis;
	if (insetStretched(node, false))
		return insetStretchedBorderSize(node, false, basis) - (node.computedStyle().box_sizing == 0 ? boxInsets(node.computedStyle(), false) : 0);
	if (node.computedStyle().height_expression >= 0) return resolveLayoutSizeExpression(static_cast<int>(&node - Tree::instance().nodes()), node.computedStyle().height_expression, false);
	if (node.computedStyle().height != kUnset) return node.computedStyle().height;
	if (node.computedStyle().height_percent != kUnset && !percentageHeightDependsOnIntrinsicSize(node))
		return resolvePercentSize(basis, node.computedStyle().height_percent);
	return basis;
}

int writingMode(const Node &node)
{
	if (!treeState().verticalWritingSeen) return 0;
	const Node *current = &node;
	while (current->computedStyle().writing_mode < 0 && current->parent >= 0)
		current = &Tree::instance().nodes()[current->parent];
	return current->computedStyle().writing_mode < 0 ? 0 : current->computedStyle().writing_mode;
}

bool rightToLeft(const Node &node)
{
	// Every text record and aligned line asks this; without an rtl node in the
	// tree the ancestor walk below always ends at ltr.
	if (!treeState().rtlSeen) return false;
	const Node *current = &node;
	while (current->computedStyle().direction < 0 && current->parent >= 0)
		current = &Tree::instance().nodes()[current->parent];
	return current->computedStyle().direction == 1;
}

struct GridAxisPlacement {
	int start = kUnset, end = kUnset, span = 1;
};

GridAxisPlacement gridAxisPlacement(int start, int end, int explicitTracks, bool absolute)
{
	GridAxisPlacement p;
	const bool startSpan = start >= kGridLineSpan, endSpan = end >= kGridLineSpan;
	p.span = std::min(kMaxGridLayoutTracks, startSpan ? start - kGridLineSpan : endSpan ? end - kGridLineSpan : 1);
	auto line = [explicitTracks](int n) { return n > 0 ? n - 1 : explicitTracks + 1 + n; };
	if (start && !startSpan) p.start = line(start);
	if (end && !endSpan) p.end = line(end);
	if (p.start != kUnset && p.end != kUnset) {
		if (p.start > p.end) std::swap(p.start, p.end);
		if (p.start == p.end) p.end = kUnset;
	}
	if (p.start != kUnset && (endSpan || !absolute) && p.end == kUnset) p.end = p.start + p.span;
	if (p.end != kUnset && (startSpan || !absolute) && p.start == kUnset) p.start = p.end - p.span;
	if (p.start != kUnset && p.end != kUnset) p.span = std::min(kMaxGridLayoutTracks, p.end - p.start);
	return p;
}

bool gridAxisReversed(const Node &parent, bool horizontal)
{
	const int mode = writingMode(parent);
	const bool inlineAxis = horizontal == (mode == 0);
	return inlineAxis ? rightToLeft(parent) != (mode == 4) : mode == 2 || mode == 3;
}

bool flexRowDirection(const ComputedStyle &style);

double preferredRatio(const Node &node)
{
	float ratio = 0;
	const int bits = (GEA_CSS_ASPECT_RATIO ? rstyle(node.computedStyle()).aspect_ratio : 0);
	std::memcpy(&ratio, &bits, sizeof(ratio));
	if (!std::isfinite(ratio)) return 0;
	// A loaded image uses its natural ratio unless one is authored without
	// `auto` (CSS Sizing 4, 5.1).
	if (ratio <= 0 && node.type == NodeType::Image && node.image_id >= 0) return ImageRenderer::naturalRatio(node);
	return std::abs(static_cast<double>(ratio));
}

int ratioTransferredSize(const Node &node, int crossBorderSize, bool horizontal)
{
	const double ratio = preferredRatio(node);
	if (ratio <= 0) return 0;
	// `auto <ratio>` (stored negative) and an image's natural ratio (nothing
	// stored) size the content box whatever box-sizing says (CSS Sizing 4, 5.1).
	float stored = 0;
	const int bits = rstyle(node.computedStyle()).aspect_ratio;
	std::memcpy(&stored, &bits, sizeof(stored));
	const bool contentBox = !node.computedStyle().box_sizing || stored <= 0;
	const int crossEdges = contentBox ? boxInsets(node.computedStyle(), !horizontal) : 0;
	const int mainEdges = contentBox ? boxInsets(node.computedStyle(), horizontal) : 0;
	const double value = std::max(0, crossBorderSize - crossEdges) * (horizontal ? ratio : 1 / ratio) + mainEdges;
	return static_cast<int>(std::min(32767.0, std::round(value)));
}

bool definiteFlexCrossSize(const Node &parent, const Node &child, bool row)
{
	const int alignment = child.computedStyle().align_self >= 0 ? child.computedStyle().align_self : parent.computedStyle().align_items;
	const int margins = row ? 5 : 10;
	return parent.computedStyle().flex_wrap == 0 && alignment == 0 && !(child.computedStyle().margin_auto & margins) &&
	       (row ? hasExplicitHeight(parent) : hasExplicitWidth(parent));
}

// CSS Flexbox 9.8.1: a single-line container's stretched item has a definite
// cross size when the container's cross size is definite — and that container
// may itself be a stretched item. definiteFlexCrossSize() above only accepts an
// AUTHORED container size, so a `display:flex` row stretched inside an auto-width
// column, inside a fixed-width app, read as indefinite: its `flex: 1` items kept
// their max-content width as basis instead of growing from zero (a long todo
// title overflowed its row). Walks only stretch links; anything else stays
// conservative (indefinite).
bool definiteStretchedSize(const Node &node, bool horizontal)
{
	if (horizontal ? hasExplicitWidth(node) : hasExplicitHeight(node)) return true;
	// The root is sized by the viewport.
	if (node.parent < 0) return horizontal;
	if (isOutOfFlowPosition(node.computedStyle().position) || intrinsicSizeConstraint(node, horizontal) ||
	    isIntrinsicSizeExpression(horizontal ? node.computedStyle().width_expression : node.computedStyle().height_expression)) return false;
	const Node &parent = Tree::instance().nodes()[node.parent];
	if (parent.computedStyle().display != kDisplayFlex) {
		// Normal flow: a block's automatic inline size fills its containing
		// block, so it is definite whenever that block's inline size is.
		// Floats and inline-level boxes shrink to fit their content.
		if (!horizontal || node.computedStyle().float_side || LayoutEngine::isInlineLevelNode(node)) return false;
		return definiteStretchedSize(parent, true);
	}
	const bool parentRow = flexRowDirection(parent.computedStyle()) != (writingMode(parent) != 0);
	// CSS Flexbox 9.8: a single-line flex container with a definite main size
	// treats its items' flexed main sizes as definite.
	if (parentRow == horizontal) return parent.computedStyle().flex_wrap == 0 && definiteStretchedSize(parent, horizontal);
	const int alignment = node.computedStyle().align_self >= 0 ? node.computedStyle().align_self : parent.computedStyle().align_items;
	if (parent.computedStyle().flex_wrap != 0 || alignment != 0 || (node.computedStyle().margin_auto & (parentRow ? 5 : 10))) return false;
	return definiteStretchedSize(parent, horizontal);
}

void applyPreferredRatio(Node &node, int availableWidth, int availableHeight)
{
	if (!preferredRatio(node) || (node.type != NodeType::View && node.type != NodeType::Image)) return;
	if (node.type != NodeType::Image && !isAtomicInline(node.computedStyle()) && LayoutEngine::isInlineLevelNode(node)) return;
	bool width = hasExplicitWidth(node), height = hasExplicitHeight(node);
	if (width && height) return;
	const Node *parent = node.parent >= 0 ? &Tree::instance().nodes()[node.parent] : nullptr;
	const bool flexItem = parent && parent->computedStyle().display == kDisplayFlex;
	if (flexItem && !width && !height) {
		const bool row = flexRowDirection(parent->computedStyle()) != (writingMode(*parent) != 0);
		if (definiteFlexCrossSize(*parent, node, row)) {
			if (row) {
				node.layout.height = clampLayoutSize(node, availableHeight - node.computedStyle().margin[0] - node.computedStyle().margin[2], false);
				height = true;
			} else {
				node.layout.width = clampLayoutSize(node, availableWidth - node.computedStyle().margin[1] - node.computedStyle().margin[3], true);
				width = true;
			}
		}
	}
	if (!width && !height) {
		// Normal block flow supplies a definite inline size. Shrink-to-fit
		// contexts keep the intrinsic width measured from their contents, and
		// an image its natural width (CSS 2.2 10.3.2).
		if (node.type != NodeType::Image && !flexItem && !node.computedStyle().float_side && !isOutOfFlowPosition(node.computedStyle().position))
			node.layout.width = clampLayoutSize(node, availableWidth - node.computedStyle().margin[1] - node.computedStyle().margin[3], true);
		width = true;
	}
	const bool horizontal = !width && height;
	layout_extent_t &target = horizontal ? node.layout.width : node.layout.height;
	const int fromRatio = ratioTransferredSize(node, horizontal ? node.layout.height : node.layout.width, horizontal);
	// Non-scrollable boxes retain a content-based minimum on the automatic axis.
	const bool contentMinimum = node.type != NodeType::Image && (horizontal ? node.computedStyle().min_width : node.computedStyle().min_height) == kUnset &&
	                            !isScrollableOverflow(horizontal ? overflowX(node.computedStyle()) : overflowY(node.computedStyle()));
	const int result = contentMinimum ? std::max<int>(target, fromRatio) : fromRatio;
	target = clampLayoutExtent(clampLayoutSize(node, result, horizontal));
}

int baselineFallbackAlignment(const Node &parent, const Node &child, int alignment, int free, bool horizontal, bool staticPosition)
{
	// In-flow baseline self-alignment falls back to self-start/self-end in the
	// subject's writing mode. An absolutely positioned box shares no baseline;
	// browsers resolve its fallback to the containing box's start/end, even when
	// the box's own direction or writing mode differs. Resolving automatic insets
	// uses the fallback edge without overflow safety; actual in-flow
	// self-alignment uses the safe fallback instead (CSS Position 3.5.1).
	if (!staticPosition && free < 0)
		return gridAxisReversed(parent, horizontal) ? 2 : 6;
	const bool last = (alignment & 15) == kAlignLastBaseline;
	return gridAxisReversed(staticPosition ? parent : child, horizontal) != last ? 2 : 6;
}

// Self-relative edges use the subject's writing mode, even when it differs
// from the containing box. Return physical start/end; flex positioning may
// subsequently express it relative to its reversed cross axis.
int physicalSelfAlignment(const Node &parent, const Node &child, int alignment, int free, bool horizontal)
{
	const int keyword = alignment & 15;
	if (keyword != kAlignSelfStart && keyword != kAlignSelfEnd && keyword != kAlignLeft && keyword != kAlignRight) return -1;
	if ((alignment & kAlignSafe) && free < 0) return gridAxisReversed(parent, horizontal) ? 2 : 6;
	if (keyword == kAlignLeft || keyword == kAlignRight) {
		if (horizontal) return keyword == kAlignRight ? 2 : 6;
		// In vertical text, left/right are line-relative and independent of
		// bidi direction. Sideways-lr alone has line-left at physical bottom.
		const int mode = writingMode(parent);
		if (mode != 0) return (mode == 4) != (keyword == kAlignRight) ? 2 : 6;
		return 6;
	}
	return gridAxisReversed(child, horizontal) != (keyword == kAlignSelfEnd) ? 2 : 6;
}

int usedGridAlignment(const Node &parent, const Node &child, int alignment, int free, bool horizontal, bool staticPosition = false)
{
	const int self = physicalSelfAlignment(parent, child, alignment, free, horizontal);
	if (self >= 0) return self;
	const int keyword = alignment & 15;
	if (keyword == 5 || keyword == kAlignLastBaseline)
		return baselineFallbackAlignment(parent, child, alignment, free, horizontal, staticPosition);
	if (keyword == 0 || keyword == 6) alignment = (alignment & ~15) | kAlignStart;
	else if (keyword == 2) alignment = (alignment & ~15) | kAlignEnd;
	return usedAlignment(alignment, free, gridAxisReversed(parent, horizontal));
}

// Half of a free space, rounded half up like a fractional edge snapped to the
// nearest pixel (12.5 -> 13, -12.5 -> -12).
int roundedHalf(int free) { return free >= -1 ? (free + 1) / 2 : -(-free / 2); }

// An absolute box with both insets of an axis set and an explicit, non-normal
// self-alignment places its margin box inside the inset-modified containing
// block (CSS Position 3, 4.4; CSS Align 3). offset is measured from the
// containing area's start. Auto margins, normal and stretch keep the CSS 2
// placement from the start inset.
bool insetAlignedOffset(const Node &containing, const Node &absolute, bool horizontal, int areaSize, int start, int end, int &offset)
{
	// justify-self works in the containing block's inline axis, align-self in its block axis.
	const int align = horizontal == (writingMode(containing) == 0) ? rstyle(absolute.computedStyle()).justify_self : absolute.computedStyle().align_self;
	if (align <= 0 || (absolute.computedStyle().margin_auto & (horizontal ? 10 : 5))) return false;
	const int before = absolute.computedStyle().margin[horizontal ? 3 : 0], after = absolute.computedStyle().margin[horizontal ? 1 : 2];
	const int free = areaSize - start - end - (horizontal ? absolute.layout.width : absolute.layout.height) - before - after;
	const int used = usedGridAlignment(containing, absolute, align, free, horizontal);
	offset = start + before + (used == 1 ? roundedHalf(free) : used == 2 ? free : 0);
	return true;
}

void gridPhysicalRange(const Node &parent, bool columns, int start, int end, int &offset, int &size)
{
	const bool horizontal = columns == (writingMode(parent) == 0);
	const int available = (horizontal ? parent.layout.width : parent.layout.height) - boxInsets(parent.computedStyle(), horizontal);
	offset = boxInset(parent.computedStyle(), horizontal ? 3 : 0) + (gridAxisReversed(parent, horizontal) ? available - end : start);
	size = std::max(0, end - start);
}

bool flexRowDirection(const ComputedStyle &style)
{
	return !style.flex_direction_explicit || (style.flex_direction & 1);
}

bool isMulticolContainer(const Node &node);
bool establishesAbsoluteContainingBlock(const Node &node);

int resolvedGap(const Node &node, bool rowGap, int width, int height)
{
	// A multicol container's column-gap separates its column boxes, not its content.
	if (isMulticolContainer(node)) return 0;
	const int length = rowGap ? node.computedStyle().row_gap : node.computedStyle().column_gap;
	const int percent = rowGap ? node.computedStyle().row_gap_percent : node.computedStyle().column_gap_percent;
	const bool vertical = writingMode(node) != 0;
	const bool horizontalAxis = rowGap == vertical;
	if (percent != kUnset) {
		// Cyclic percentage gaps have zero used size in an indefinite flex axis.
		if (horizontalAxis ? !hasExplicitWidth(node) : !hasExplicitHeight(node)) return 0;
		return std::max(0, resolvePercentSize(horizontalAxis ? width : height, percent));
	}
	return std::max(0, length == kUnset ? node.computedStyle().gap : length);
}

int clampBorderSize(LayoutEngine &engine, const Node &node, int size, bool horizontal)
{
	return clampLayoutSize(node, size, horizontal);
}

static bool isInlineLevelTag(const char *tag);
static bool inlineBoxView(const Node &n);
bool blockLevelView(const Node &node);
bool splitInlineWrapper(const Node *nodes, int id);

// The physical side (0 top, 1 right, 2 bottom, 3 left) of a margin-trim flag
// bit of a container: block-start, block-end, inline-start, inline-end.
int marginTrimSide(const Node &container, int flag)
{
	const int mode = writingMode(container);
	const bool inlineAxis = flag >= 2, end = flag & 1;
	const bool reversed = inlineAxis ? rightToLeft(container) != (mode == 4) : mode == 2 || mode == 3;
	const int start = inlineAxis == (mode == 0) ? 3 : 0;
	return reversed != end ? (start + 2) % 4 : start;
}

// Margins zeroed by margin-trim for one layout pass, restored when it ends.
struct TrimmedMargins {
	struct Entry { int child, side; int16_t value; bool automatic; };
	std::vector<Entry> entries;
	void cut(int child, int side)
	{
		Node &item = Tree::instance().nodes()[child];
		if (!item.computedStyle().margin[side] && !(item.computedStyle().margin_auto & (1 << side))) return;
		entries.push_back({child, side, item.computedStyle().margin[side], static_cast<bool>(item.computedStyle().margin_auto & (1 << side))});
#if GEA_CSS_MARGINS
		item.mutableStyle().margin[side] = 0;
#endif
#if GEA_CSS_MARGIN_AUTO
		item.mutableStyle().margin_auto &= static_cast<uint8_t>(~(1 << side));
#endif
	}
	void restore()
	{
		Node *nodes = Tree::instance().nodes();
		for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
#if GEA_CSS_MARGINS
			nodes[it->child].mutableStyle().margin[it->side] = it->value;
#endif
#if GEA_CSS_MARGIN_AUTO
			if (it->automatic) nodes[it->child].mutableStyle().margin_auto |= static_cast<uint8_t>(1 << it->side);
#endif
		}
		entries.clear();
	}
	~TrimmedMargins() { restore(); }
};

class FlexLayoutPass {
public:
	FlexLayoutPass(LayoutEngine &engine, Node &node, int *children, int childCount, bool isRow, int mainAvail, int padWidth, int padHeight, FlexLine *lines, bool inlineRow = false, bool assignedSize = false)
		: engine_(engine),
		  node_(node),
		  children_(children),
		  childCount_(childCount),
		  isRow_(isRow),
		  inlineRow_(inlineRow && isRow),
		  assignedSize_(assignedSize),
		  mainAvail_(mainAvail),
		  padWidth_(padWidth),
		  padHeight_(padHeight),
		  lines_(lines)
	{
		const bool logicalRow = node.computedStyle().display == kDisplayFlex ? flexRowDirection(node.computedStyle()) : isRow;
		mainGap_ = resolvedGap(node, !logicalRow, padWidth, padHeight);
		crossGap_ = resolvedGap(node, logicalRow, padWidth, padHeight);
		// Most containers fit the shared 32-line storage. Allocate extra lines
		// only for a wrapping container that can actually exceed it.
		if (node.computedStyle().display == kDisplayFlex && node.computedStyle().flex_wrap && childCount > kMaxFlexLines) {
			extraLines_.resize(childCount);
			lines_ = extraLines_.data();
		}
	}

	void measureChildren()
	{
		for (int i = 0; i < childCount_; i++) {
			const int child = children_[i];
			int childAvailWidth = isRow_ ? mainAvail_ : padWidth_;
			int childAvailHeight = isRow_ ? padHeight_ : mainAvail_;
			const int count = (GEA_CSS_FLEX_LINE_COUNT ? rstyle(node_.computedStyle()).flex_line_count : 1);
			const Node &item = Tree::instance().nodes()[child];
			if (node_.computedStyle().display == kDisplayFlex && node_.computedStyle().flex_wrap && count > 1) {
				// The specified count limits available cross space even for normal
				// wrapping. Percentage cross sizes retain the container's basis.
				const auto available = [&](int size) {
					return static_cast<int>(std::max<std::int64_t>(0, (static_cast<std::int64_t>(size) -
					                        static_cast<std::int64_t>(count - 1) * crossGap_) / count));
				};
				if (isRow_ && hasExplicitHeight(node_) && !hasExplicitHeight(item)) childAvailHeight = available(childAvailHeight);
				if (!isRow_ && !hasExplicitWidth(item)) childAvailWidth = available(childAvailWidth);
			}
			if (node_.computedStyle().display == kDisplayFlex && hasFlexBasis(item)) {
				const int basis = resolveLayoutFlexBasis(child, flexPercentageBasis(), isRow_);
				FlexBasisScope scope(item, isRow_, basis);
				engine_.layoutNode(child, childAvailWidth, childAvailHeight);
			} else {
				engine_.layoutNode(child, childAvailWidth, childAvailHeight);
			}
			if (node_.computedStyle().display == kDisplayFlex) {
				applyFlexBasis(i, child);
				Node &item = Tree::instance().nodes()[child];
				// A growing item with a zero flex basis (`flex: 1`) starts from zero; its
				// automatic minimum floors the FINAL flexed size (growFlexChildren), not the
				// basis. Flooring the basis hands content-bearing items a head start over their
				// siblings and unbalances equal-flex rows (a tic-tac-toe cell holding "X" grew
				// wider than its empty neighbours).
				if (!zeroBasisGrowItem(item)) {
					const int floor = automaticMinimumMainSize(item);
					layout_extent_t &main = isRow_ ? item.layout.width : item.layout.height;
					if (main < floor) { main = clampLayoutExtent(floor); engine_.repositionChildren(child); }
				}
			}
		}
	}

	void layoutLines(bool autosize)
	{
		const int originalWidth = node_.layout.width, originalHeight = node_.layout.height;
		int lineCount = buildLines();
		// Trimmed margins stay zero until this pass ends.
		TrimmedMargins trimmed;
		trimEdgeMargins(lineCount, trimmed);
		expandCrossSizes(lineCount, autosize);
		if (autosize) autosizeParent(lineCount);
		positionLines(lineCount);
		if (node_.computedStyle().display != kDisplayFlex) return;
		Node *nodes = Tree::instance().nodes();
		bool collapsed = false;
		for (int i = 0; i < childCount_; ++i) collapsed |= isCollapsedFlexItem(nodes[children_[i]]);
		if (!collapsed) return;

		// Flexbox 9.4: remember the original (including stretched) line size,
		// then restart with zero-main-size struts. Compact the child list only
		// AFTER assigning struts to lines, so allocation, gaps, auto margins,
		// baselines and alignment all operate on the surviving items alone.
		std::vector<int> struts(childCount_, -1);
		for (int line = 0; line < lineCount; ++line)
			for (int i = lines_[line].start; i < lines_[line].start + lines_[line].count; ++i)
				if (isCollapsedFlexItem(nodes[children_[i]])) struts[i] = lines_[line].crossSize;
		node_.layout.width = originalWidth;
		node_.layout.height = originalHeight;
		measureChildren();
		lineCount = buildCollapsedLines(struts);
		expandCrossSizes(lineCount, autosize);
		if (autosize) autosizeParent(lineCount);
		positionLines(lineCount);
	}

	// Flex line packing. An inline formatting context does NOT come through here —
	// layoutInlineFlow owns it — because flex lines cannot express one: their items
	// are atomic, so a text run may neither share a line with its neighbours nor
	// split across two.
	int buildLines()
	{
		if (node_.computedStyle().display == kDisplayFlex && (node_.computedStyle().flex_wrap & 4)) return buildBalancedLines();
		int lineStart = 0;
		int lineMain = 0;
		int lineCross = 0;
		int gapCount = 0;
		int lineCount = 0;
		Node *nodes = Tree::instance().nodes();

		for (int i = 0; i < childCount_; i++) {
			const int child = children_[i];
			Node &childNode = nodes[child];
			const int childMain = isRow_
				? (childNode.layout.width + childNode.computedStyle().margin[1] + childNode.computedStyle().margin[3])
				: (childNode.layout.height + childNode.computedStyle().margin[0] + childNode.computedStyle().margin[2]);
			const int childCross = isRow_
				? (childNode.layout.height + childNode.computedStyle().margin[0] + childNode.computedStyle().margin[2])
				: (childNode.layout.width + childNode.computedStyle().margin[1] + childNode.computedStyle().margin[3]);

			const int withGap = gapCount > 0 ? mainGap_ : 0;
			if (node_.computedStyle().display == kDisplayFlex && node_.computedStyle().flex_wrap && lineMain + childMain + withGap > flexWrapLimit() && gapCount > 0) {
				appendLine(lineCount, lineStart, gapCount, lineMain, lineCross);
				lineStart = i;
				lineMain = childMain;
				lineCross = childCross;
				gapCount = 1;
			} else {
				lineMain += childMain + withGap;
				if (childCross > lineCross) lineCross = childCross;
				gapCount++;
			}
		}

		if (gapCount > 0) appendLine(lineCount, lineStart, gapCount, lineMain, lineCross);
		return lineCount;
	}

	// Lays this node's children out as a sequence of LINE BOXES — a real inline
	// formatting context. Flex line packing cannot express one: it treats every
	// item as ATOMIC, so a text run that overflows the space left on a line is
	// pushed whole onto the next one and the line before it ends far short of the
	// right edge (typography's mixed-composition paragraphs lost ~40% of every
	// line to that). CSS instead lets a run START on the line box it inherits,
	// wrap its remainder at the block's left edge, and hand the pen to the next
	// box on its LAST line.
	//
	// One forward walk. Per line box it first SCANS ahead to learn which items
	// share it — and therefore the line's ascent, and so its baseline — then
	// places them. The scans partition the item list, so the pass is linear.
	// text-wrap: balance (CSS Text 4). Lines break as if the box were as narrow
	// as it can be without needing more lines, found by bisection; alignment and
	// the box's own size still use the full width. Like Chrome, only paragraphs
	// of up to six lines are balanced.
	InlineFlowExtent layoutInlineFlow(bool autosize, bool anonymous = false)
	{
		const int full = mainAvail_ < 0 ? 0 : mainAvail_;
		if (node_.computedStyle().text_wrap_style != 1 || intrinsicWidthConstraint(node_) == 1 || full <= 0 ||
		    (LayoutEngine::isCssInlineLevelBox(node_) && LayoutEngine::isInlineLevelNode(node_)))
			return layoutInlineFlowAt(autosize, anonymous, -1);
		// Under line-clamp only the items before the clamp point are balanced,
		// once the clamp container has found it (recordClampBalance), and a
		// line breaks before the first item after it.
		int items = childCount_;
		bool forcedBreak = false;
#if GEA_CSS_LINE_CLAMP
		Node *nodes = Tree::instance().nodes();
		const int self = static_cast<int>(&node_ - nodes);
		if (underLineClamp(nodes, self)) {
			const auto found = gClampBalance.find(self);
			if (found == gClampBalance.end() || found->second.partial) return layoutInlineFlowAt(autosize, anonymous, -1);
			if (found->second.boundary >= 0) {
				items = -1;
				for (int k = 0; k < childCount_ && items < 0; ++k)
					for (int n = found->second.boundary; n >= 0 && n != self; n = nodes[n].parent)
						if (children_[k] == n) { items = k; break; }
				if (items <= 0) return layoutInlineFlowAt(autosize, anonymous, -1);
				forcedBreak = !found->second.partial;
			}
		}
#endif
		const int width = node_.layout.width, height = node_.layout.height;
		const int count = childCount_;
		auto restore = [&] { node_.layout.width = width; node_.layout.height = height; };
		childCount_ = items;
		layoutInlineFlowAt(autosize, anonymous, -1);
		const int lines = flowLineCount_;
		int lo = 0, hi = full;  // lo needs more lines; hi keeps them
		if (lines >= 2 && lines <= 6) {
			while (hi - lo > 1) {
				const int mid = lo + (hi - lo) / 2;
				restore();
				layoutInlineFlowAt(autosize, anonymous, mid);
				(flowLineCount_ > lines ? lo : hi) = mid;
			}
		}
		childCount_ = count;
		restore();
		const InlineFlowExtent natural = layoutInlineFlowAt(autosize, anonymous, -1);
		if (hi == full && !forcedBreak) return natural;
		const int naturalWidth = node_.layout.width;
		restore();
		InlineFlowExtent extent = layoutInlineFlowAt(autosize, anonymous, hi, items, forcedBreak);
		// The box keeps the size its unbalanced lines gave it.
		extent.width = natural.width;
		if (autosize) node_.layout.width = naturalWidth;
		return extent;
	}

	// breakWidth: the line breaking width (-1: the content width) for the lines
	// that start before item balanceItems (-1: all); forcedBreak also ends a
	// line before that item.
	InlineFlowExtent layoutInlineFlowAt(bool autosize, bool anonymous, int breakWidth, int balanceItems = -1, bool forcedBreak = false)
	{
		Node *nodes = Tree::instance().nodes();
		flowLineCount_ = 0;
		const int parentId = static_cast<int>(&node_ - nodes);
		widenedRuns_.clear();
		int firstLineStyleOwner = -1;
#if GEA_CSS_FIRST_LINE
		firstLineStyleOwner = firstLineOwner(nodes, parentId, false);
		// Text items before the first forced break take the owner's
		// ::first-line text styles while that break ends the first line; a
		// line that wraps first lays out again in the cascaded styles.
		for (int k = 0; k < childCount_; ++k) restoreFirstLineRun(nodes, children_[k]);
		int styledFirstLine = -1;
		if (const int owner = firstLineStylesRejected_ ? -1 : firstLineOwner(nodes, parentId, true);
		    owner >= 0 && (!anonymous || flowOpensBlock(nodes, parentId, childCount_ ? children_[0] : -1))) {
			int lineBreak = -1;
			for (int k = 0; k < childCount_ && lineBreak < 0; ++k)
				if (isLineBreak(nodes[children_[k]])) lineBreak = k;
			if (lineBreak > 0) {
				for (int k = 0; k < lineBreak; ++k)
					if (nodes[children_[k]].type == NodeType::Text) applyFirstLineRun(nodes, children_[k], rareDataFor(owner)->firstLineText);
				styledFirstLine = lineBreak;
			}
		}
		int firstLineEnd = -1;
		bool firstLineWrapped = false;
#endif
		const bool captureFirstLine = firstLineStyleOwner >= 0;
#if GEA_CSS_FIRST_LINE
		// Runs that leave this formatting context must not keep an old fragment
		// rectangle. A nested inline flow may write its own first-line fragment
		// later in the same layout pass.
		for (int i = 0; i < childCount_; ++i) {
			const int child = children_[i];
			if (NodeRareData *rare = rareDataFor(child)) rare->firstLineFragment.valid = false;
			const int run = transparentInlineRun(nodes[child]);
			if (run >= 0) if (NodeRareData *rare = rareDataFor(run)) rare->firstLineFragment.valid = false;
		}
#endif
		std::vector<std::pair<int, int>> staticBoundaries;
		int flowIndex = 0;
		// Split inline wrappers lend their children to this flow, out-of-flow
		// ones included. Inside an inline box block-level boxes take static
		// positions from the lines too, as it has no block layout of its own.
		const bool inlineBox = LayoutEngine::isCssInlineLevelBox(node_) && LayoutEngine::isInlineLevelNode(node_);
		// A right-to-left inline on left-to-right lines reverses its content.
		int lineBlock = parentId;
		while (lineBlock >= 0 && LayoutEngine::isCssInlineLevelBox(nodes[lineBlock])) lineBlock = nodes[lineBlock].parent;
		const bool ltrLines = lineBlock >= 0 && !rightToLeft(nodes[lineBlock]);
		// A flow laid out from a later piece of its parent's content first passes
		// siblings an earlier piece holds. Boxes among them were placed there.
		bool earlierPiece = false;
		auto collectStaticBoundaries = [&](auto &&self, int parent) -> void {
			for (int child = nodes[parent].first_child; child >= 0; child = nodes[child].next_sibling) {
				if (isLayoutExcluded(nodes[child]) || suppressAnonymousWhitespace(nodes, parent, child)) continue;
				if (isOutOfFlowPosition(nodes[child].computedStyle().position)) {
					if (earlierPiece) continue;
					if (auto *rare = rareDataFor(child)) rare->inlineStaticPosition.valid = false;
					if (parent != parentId || inlineBox || LayoutEngine::isCssInlineLevelBox(nodes[child], true))
						staticBoundaries.emplace_back(flowIndex, child);
					continue;
				}
				if (splitInlineWrapper(nodes, child) &&
				    std::find(children_, children_ + childCount_, child) == children_ + childCount_) {
					self(self, child);
					continue;
				}
				const int *held = std::find(children_ + flowIndex, children_ + childCount_, child);
				if (held != children_ + childCount_) {
					flowIndex = static_cast<int>(held - children_) + 1;
					earlierPiece = false;
				} else if (flowIndex == 0 && childCount_ > 0) {
					earlierPiece = true;
				} else {
					flowIndex = childCount_;
				}
			}
		};
		collectStaticBoundaries(collectStaticBoundaries, parentId);
		int contentW = mainAvail_ < 0 ? 0 : mainAvail_;
		if (intrinsicWidthConstraint(node_) == 1) {
			int pendingWord = 0;
			for (int i = 0; i < childCount_; ++i) {
				const Node &child = nodes[children_[i]];
				if (isLineBreak(child)) { pendingWord = 0; continue; }
				const int wrappedRun = transparentInlineRun(child);
				if (child.type == NodeType::Text || wrappedRun >= 0) {
					contentW = std::max(contentW, TextRenderer::minContentWidth(wrappedRun >= 0 ? nodes[wrappedRun] : child, &pendingWord));
				} else {
					contentW = std::max(contentW, child.layout.width + child.computedStyle().margin[1] + child.computedStyle().margin[3]);
					pendingWord = 0;
				}
			}
		}
		// Line breaking budgets; alignment still uses contentW.
		int breakW = contentW;
		const int contentLeft = boxInset(node_.computedStyle(), 3);
		const int contentTop = boxInset(node_.computedStyle(), 0);
		const int gapStyle = mainGap_;

		const bool blockOpensItsFirstLine = startsFormattingLine(nodes, parentId);
		int i = 0;
		int lineTop = contentTop;
		int flowBottom = contentTop;
		int maxLineWidth = 0;
		int firstLineHeight = 0;
		// Carried across a wrapped run: the pen its last line ended at, that
		// line's already-fixed baseline, and the ascent/descent it contributes.
		// A <span> transparent to its paragraph's inline flow is also laid out on
		// its own (measured, repositioned), with its run as its only content. The
		// run must keep the first line the paragraph gave it, starting at the pen
		// the span inherited: otherwise that line is re-broken for the full width
		// and drawn from the paragraph's left edge, over what precedes the span.
		int penStart = node_.render.inline_fragmented && node_.type == NodeType::View && node_.layout.inline_indent > 0
		    ? node_.layout.inline_indent : 0;
		bool continuing = false;
		int continuedBaseline = 0;
		// The wrapped run (and the item holding it) whose last line opens the
		// current continuation line.
		int continuedRun = -1, continuedItem = -1;
		for (int k = 0; k < childCount_; ++k) {
			const int run = transparentInlineRun(nodes[children_[k]]);
			for (const int id : {children_[k], run})
				if (id >= 0) if (NodeRareData *rare = rareDataFor(id)) rare->wrapDrop = rare->lastLineDrop = 0;
		}
		int inheritedAscent = 0;
		int inheritedDescent = 0;
		std::vector<bool> staticCaptured(staticBoundaries.size(), false);
		std::vector<FirstLineFragmentCandidate> firstLineCandidates;
		auto captureStaticBoundary = [&](int boundary, int pen, std::vector<int> &captured,
		                                 bool continuationLine = false) {
			for (std::size_t k = 0; k < staticBoundaries.size(); ++k) {
				if (staticCaptured[k] || staticBoundaries[k].first != boundary) continue;
				staticCaptured[k] = true;
				captured.push_back(staticBoundaries[k].second);
				NodeRareData &rare = ensureRareData(staticBoundaries[k].second);
				rare.inlineStaticPosition.continuationLine =
				    continuationLine && LayoutEngine::isCssInlineLevelBox(node_);
				rare.inlineStaticPosition.x = clampInt16(
				    (rare.inlineStaticPosition.continuationLine ? 0 : contentLeft) + pen);
				rare.inlineStaticPosition.afterContent = pen > 0 || continuationLine;
				rare.inlineStaticPosition.anchorRight = false;
				rare.inlineStaticPosition.flowNode = static_cast<std::int16_t>(parentId);
			}
		};

		while (i < childCount_) {
			// A line box that opens as the tail of a wrapped run already has content
			// even if no further item joins it.
			const bool lineIsContinuation = continuing;
			breakW = breakWidth >= 0 && (balanceItems < 0 || i < balanceItems) ? std::min(contentW, breakWidth) : contentW;
			int pen = penStart;
			int lineAscent = inheritedAscent;
			int lineDescent = inheritedDescent;
			int j = i;
			int wrapIdx = -1;
			int wrapRun = -1;
			int wrapSpans = 0;
			int wrapAdvance = 0;
			int wrapLastWidth = 0;
			bool wrapEndsWithBreak = false;
			bool lineAligned = false;
			int topItemHeight = 0, bottomItemHeight = 0;
			std::vector<int> lineStaticChildren;

			for (; j < childCount_; j++) {
				if (forcedBreak && j == balanceItems && (j > i || lineIsContinuation)) break;
				captureStaticBoundary(j, pen, lineStaticChildren, lineIsContinuation || i > 0);
				const int child = children_[j];
				Node &cn = nodes[child];
				const int marginL = cn.computedStyle().margin[3];
				const int marginR = cn.computedStyle().margin[1];
				const int gap = pen > 0 ? gapStyle : 0;

				if (isLineBreak(cn)) {
					// A BR closes this line even under white-space:nowrap/pre.
					// It contributes its inherited line metrics to an otherwise
					// empty line, but does not create a trailing phantom line.
					lineAscent = std::max(lineAscent, childBaseline(cn));
					lineDescent = std::max(lineDescent, cn.layout.height - childBaseline(cn));
					++j;
					break;
				}

				// The run this item contributes to the line: itself when it IS a text
				// run, or the one inside a transparent <span> wrapper.
				const int innerRun = isFragmentableRun(cn) ? -1 : transparentInlineRun(cn);
				Node &subject = innerRun >= 0 ? nodes[innerRun] : cn;
				// Set below only for a run that wraps across this paragraph's lines.
				cn.render.inline_fragmented = 0;
				subject.render.inline_fragmented = 0;
				if (isFragmentableRun(subject)) {
					const int padH = boxInset(subject.computedStyle(), 1) + boxInset(subject.computedStyle(), 3);
					const int padV = boxInset(subject.computedStyle(), 0) + boxInset(subject.computedStyle(), 2);
					// Budgets are TEXT widths: the run's own padding is part of its box,
					// not of the line it can fill.
					const int rest = breakW - marginL - marginR - padH;
					const int firstAvail = rest - pen - gap;
					// A leading space also collapses into one that ends the item before it.
					const bool atLineStart = pen == 0 ? j > 0 || blockOpensItsFirstLine : j > 0 && endsWithCollapsibleSpace(nodes[children_[j - 1]]);
					const InlineFlowMeasure m =
					    TextRenderer::measureInlineFlow(subject, firstAvail, rest, atLineStart);
					// Without real line metrics childFirstBaseline reports the box's
					// bottom edge, which is only a baseline for a ONE-line box. Such a
					// run keeps flowing whole, exactly as before.
					const bool haveLineMetrics =
					    m.lineAdvance > 0 &&
					    childBaseline(subject) <= boxInset(subject.computedStyle(), 0) + m.lineAdvance;
					if (m.lineCount > 0 && haveLineMetrics) {
						// Its first WORD does not fit what is left: the run starts the
						// next line box rather than overflowing it or being cut open.
						// A collapsible space after its first word HANGS past the edge
						// (CSS, AppKit and every text system trim it), so only the glyphs
						// have to fit; counting the space wrapped a word the native text
						// field keeps, and the box came out a line taller than it draws.
						if (pen > 0 && m.firstLineWidth - m.firstLineTrailingSpace > firstAvail && !collapsibleSpaceOnly(subject)) break;
						// Nor when the word it ends goes on into the items after it.
						if (pen > 0 && m.lineCount == 1 && !m.endsWithBreak && (j == 0 || trailingSoftWrap(nodes[children_[j - 1]]) || leadingSoftWrap(cn)) &&
						    m.firstLineWidth - m.firstLineTrailingSpace + gluedAfter(nodes, j) > firstAvail && !collapsibleSpaceOnly(subject)) break;
						const int boxH = m.lineCount * m.lineAdvance + padV;
						const bool wraps = m.lineCount > 1 || m.endsWithBreak;
						const int boxW = wraps ? rest + padH : m.firstLineWidth + padH;
						const int indent =
						    (wraps ? pen + gap : 0) + m.firstLineIndentAdjust;
						const bool firstLineFragment = captureFirstLine && i == 0 && m.firstLineWidth > 0;
						const int fragmentItemX = wraps ? contentLeft + marginL : contentLeft + pen + gap + marginL;
						// The text-command indent compensates for collapsed leading
						// whitespace; that discarded space is not part of the fragment.
						const int firstLineFragmentX = fragmentItemX + (wraps ? pen + gap : 0);
						const int firstLineFragmentWidth = m.firstLineWidth + padH;
						subject.layout.height = clampLayoutExtent(boxH);
						subject.layout.width = clampLayoutExtent(boxW);
						subject.layout.inline_indent = clampInt16(indent);
						subject.render.inline_fragmented = wraps;
						cn.render.inline_fragmented = wraps;
						if (innerRun >= 0) {
							// The wrapper is transparent: it takes the run's box exactly, and
							// the run sits at its origin, so childFirstBaseline's recursion
							// through the wrapper still lands on the run's own baseline.
							subject.layout.x = 0;
							subject.layout.y = 0;
							cn.layout.height = clampLayoutExtent(boxH);
							cn.layout.width = clampLayoutExtent(boxW);
							cn.layout.inline_indent = clampInt16(indent);
						}
						if (wraps) {
							const int ascent = cn.computedStyle().margin[0] + childBaseline(cn);
							const int descent = runLineDescent(subject, m.lineAdvance);
							if (ascent > lineAscent) lineAscent = ascent;
							if (descent > lineDescent) lineDescent = descent;
							pen += gap + marginL + m.firstLineWidth + marginR + padH;
							if (m.maxLineWidth + padH > maxLineWidth) maxLineWidth = m.maxLineWidth + padH;
							wrapIdx = j;
							wrapRun = innerRun >= 0 ? innerRun : child;
							wrapSpans = m.lineCount;
							wrapAdvance = m.lineAdvance;
							wrapLastWidth = m.lastLineWidth + padH;
							wrapEndsWithBreak = m.endsWithBreak;
							if (firstLineFragment)
								firstLineCandidates.push_back({innerRun >= 0 ? innerRun : child,
								                              firstLineFragmentX, firstLineFragmentWidth,
								                              m.lineAdvance + padV, j, m.firstLineTrailingSpace});
							j++;
							break;  // the run closes this line box
						}
					}
				} else {
					cn.layout.inline_indent = 0;
				}

				const int lead = collapsedLead(nodes, j, pen == 0 && !lineIsContinuation);
				const int itemMain = cn.layout.width + marginL + marginR - lead;
				// An item starts the next line only where the line may break, and only
				// when it does not fit together with what no break opportunity
				// separates from it: nowrap text and words split across items stay
				// together. Collapsible spaces hang instead.
				if (pen > 0 && !collapsibleSpaceOnly(cn) &&
				    (j == 0 || trailingSoftWrap(nodes[children_[j - 1]]) || leadingSoftWrap(cn)) &&
				    pen + gap + (isFragmentableRun(subject) ? itemMain : gluedWidth(nodes, j, false)) > breakW) break;
				if (isFragmentableRun(subject) && captureFirstLine && i == 0) {
					const int padH = boxInset(subject.computedStyle(), 1) + boxInset(subject.computedStyle(), 3);
					const int rest = breakW - marginL - marginR - padH;
					const InlineFlowMeasure m = TextRenderer::measureInlineFlow(
					    subject, rest - pen - gap, rest,
					    pen == 0 ? j > 0 || blockOpensItsFirstLine : j > 0 && endsWithCollapsibleSpace(nodes[children_[j - 1]]));
					if (m.lineCount > 0 && m.firstLineWidth > 0) {
							firstLineCandidates.push_back({innerRun >= 0 ? innerRun : child,
								                              contentLeft + pen + gap + marginL,
								                              m.firstLineWidth + padH,
								                              m.lineAdvance + boxInset(subject.computedStyle(), 0) + boxInset(subject.computedStyle(), 2),
								                              j, m.firstLineTrailingSpace});
					}
				}
				const bool edgeAligned = cn.computedStyle().vertical_align == 1 || cn.computedStyle().vertical_align == 2;
				// A contentless inline box adds no height to its line (lineExtent).
				const int outerHeight = edgeAligned && !contentlessInlineBox(cn) ? cn.computedStyle().margin[0] + cn.layout.height + cn.computedStyle().margin[2] : 0;
				if (cn.computedStyle().vertical_align) lineAligned = true;
				if (cn.computedStyle().vertical_align == 1) topItemHeight = std::max(topItemHeight, outerHeight);
				else if (cn.computedStyle().vertical_align == 2) bottomItemHeight = std::max(bottomItemHeight, outerHeight);
				else {
					int ascent = 0, descent = 0;
					lineExtent(cn, ascent, descent);
					if (ascent > lineAscent) lineAscent = ascent;
					if (descent > lineDescent) lineDescent = descent;
				}
				pen += gap + itemMain;
			}
			// A line with vertically aligned items is sized as CSS sizes it: from
			// the block's strut and every item's reach, which may be negative when
			// the line-height is below the font size. top/bottom items only grow a
			// line shorter than themselves.
			if (lineAligned) {
				const auto strut = TextRenderer::inlineFontMetrics(node_.computedStyle());
				lineAscent = lineIsContinuation ? std::max(strut.strutAscent, inheritedAscent) : strut.strutAscent;
				lineDescent = lineIsContinuation ? std::max(strut.strutDescent, inheritedDescent) : strut.strutDescent;
				for (int k = i; k < j; ++k) {
					const Node &item = nodes[children_[k]];
					if (item.computedStyle().vertical_align == 1 || item.computedStyle().vertical_align == 2) continue;
					int ascent = 0, descent = 0;
					if (k == wrapIdx) {
						const int run = isFragmentableRun(item) ? -1 : transparentInlineRun(item);
						ascent = item.computedStyle().margin[0] + childBaseline(item);
						descent = runLineDescent(run >= 0 ? nodes[run] : item, wrapAdvance);
					} else if (isLineBreak(item)) {
						ascent = childBaseline(item);
						descent = item.layout.height - childBaseline(item);
					} else {
						lineExtent(item, ascent, descent);
					}
					lineAscent = std::max(lineAscent, ascent);
					lineDescent = std::max(lineDescent, descent);
				}
				if (bottomItemHeight > lineAscent + lineDescent) lineAscent = bottomItemHeight - lineDescent;
				if (topItemHeight > lineAscent + lineDescent) lineDescent = topItemHeight - lineAscent;
			}
			const bool endedWithBreak = j > i && isLineBreak(nodes[children_[j - 1]]);
			const bool trailingWrappedStaticBoundary = j >= childCount_ && !endedWithBreak && wrapIdx >= 0;
			if (j >= childCount_ && !endedWithBreak && !trailingWrappedStaticBoundary)
				captureStaticBoundary(childCount_, pen, lineStaticChildren, lineIsContinuation || i > 0);

			if (pen > maxLineWidth) maxLineWidth = pen;

			int baseline = continuing ? continuedBaseline : lineTop + lineAscent;
			// A continuation line with taller items than the run's last line
			// lowers its baseline, and that line of the run with it.
			if (continuing && continuedRun >= 0 && lineAscent > inheritedAscent) {
				const int drop = lineAscent - inheritedAscent;
				baseline += drop;
				ensureRareData(continuedRun).lastLineDrop = clampInt16(drop);
				nodes[continuedRun].layout.height = clampLayoutExtent(nodes[continuedRun].layout.height + drop);
				if (continuedItem != continuedRun)
					nodes[continuedItem].layout.height = clampLayoutExtent(nodes[continuedItem].layout.height + drop);
			}
			lineTop = baseline - lineAscent;
			int lineCross = lineAscent + lineDescent;
			if (lineCross < 0) lineCross = 0;
			const int actualLineCross = lineCross;
			for (int id : lineStaticChildren) {
				auto &position = ensureRareData(id).inlineStaticPosition;
				position.y = clampInt16(lineTop);
				position.lineHeight = clampInt16(actualLineCross);
				position.valid = true;
				// Content precedes a box in visual order, as LayoutNG reads the line.
				// Inside a right-to-left inline on a left-to-right line, what follows
				// the box on its line is what stands before it.
				const int owner = nodes[id].parent;
				if (ltrLines && !lineIsContinuation && blockLevelView(nodes[id]) && owner >= 0 && owner != parentId &&
				    rightToLeft(nodes[owner])) {
					int boundary = childCount_;
					for (const auto &entry : staticBoundaries)
						if (entry.second == id) boundary = entry.first;
					// Only a split inline lends this flow its content, so the whole line
					// is visible here. Before the inline its line runs left to right;
					// within it, what follows the box stands before it.
					bool precedes = false;
					for (int k = i; k < j && !precedes; ++k) {
						const Node &item = nodes[children_[k]];
						if (isLineBreak(item) || item.layout.width <= 0) continue;
						int up = children_[k];
						while (up >= 0 && up != owner) up = nodes[up].parent;
						precedes = (up == owner) == (k >= boundary);
					}
					position.afterContent = precedes;
					// Nothing stands before the box: it opens the reversed run.
					if (!precedes)
						for (int k = i; k < boundary && k < j; ++k)
							position.x = clampInt16(position.x - nodes[children_[k]].layout.width);
				}
			}
			if (i == 0) firstLineHeight = lineCross;
#if GEA_CSS_FIRST_LINE
			if (i == 0) {
				firstLineEnd = j;
				firstLineWrapped = wrapIdx >= 0;
			}
#endif
			// The one case the flex path's expandCrossSizes is observable here: a
			// lone line box in a block with a definite height fills it, so
			// `align-self: center/end` on an inline child has room to work.
			if (!anonymous && i == 0 && j >= childCount_ && wrapIdx < 0 && hasExplicitHeight(node_) &&
			    padHeight_ > lineCross)
				lineCross = padHeight_;

			// text-align moves a line of single-line items as a whole. A text run
			// that owns its line, or wraps across lines, is aligned by the drawer.
			// An inline box whose content fits one line is part of its parent's
			// line, which aligns the box whole: inside it nothing moves.
			const int contentEnd = j > i && isLineBreak(nodes[children_[j - 1]]) ? j - 1 : j;
			const bool soleRun = !lineIsContinuation && contentEnd - i == 1 && nodes[children_[i]].type == NodeType::Text;
			const bool boxLine = inlineBox && i == 0 && j >= childCount_;
			const int align = !boxLine && !lineIsContinuation && wrapIdx < 0 && !soleRun && contentEnd > i ? LayoutEngine::physicalTextAlign(node_) : 0;
			int lineShift = 0;
			if (align) {
				const int used = pen - hangingSpace(nodes[children_[contentEnd - 1]]);
				lineShift = std::max(0, align == 1 ? (contentW - used) / 2 : contentW - used);
				for (int id : lineStaticChildren) ensureRareData(id).inlineStaticPosition.x += lineShift;
			}
			placeLineItems(nodes, i, j, contentLeft, contentW, lineTop, lineCross, baseline, penStart,
			               !lineIsContinuation, lineShift, align != 0 || boxLine);
#if GEA_CSS_FIRST_LINE
			if (i == 0 && captureFirstLine) {
				int firstFormattedLineHeight = actualLineCross;
				if (!firstLineCandidates.empty()) firstFormattedLineHeight = 0;
				for (const auto &candidate : firstLineCandidates)
					firstFormattedLineHeight = std::max(firstFormattedLineHeight, candidate.height);
				if (firstLineStyleOwner == parentId) {
					auto &style = ensureRareData(parentId).firstLineBackground;
					if (!style.lineValid) {
						style.lineY = clampInt16(lineTop);
						style.lineHeight = clampInt16(firstFormattedLineHeight);
						style.lineContextNode = static_cast<std::int16_t>(parentId);
						style.lineValid = actualLineCross > 0;
					}
				} else if (firstLineStyleOwner >= 0 && !LayoutEngine::isCssInlineLevelBox(node_)) {
					// A nested inline's local first line may ultimately land on a
					// later owner line. The owner's inline pass chooses that anchor;
					// only an eligible first block child can supply it from below.
					auto &style = ensureRareData(firstLineStyleOwner).firstLineBackground;
					if (!style.lineValid) {
						style.lineY = clampInt16(lineTop);
						style.lineHeight = clampInt16(firstFormattedLineHeight);
						style.lineContextNode = static_cast<std::int16_t>(parentId);
						style.lineValid = actualLineCross > 0;
					}
				}
				for (const auto &candidate : firstLineCandidates) {
					if (candidate.node < 0 || candidate.node >= Tree::instance().nodeCount()) continue;
					auto &fragment = ensureRareData(candidate.node).firstLineFragment;
					fragment.x = clampInt16(candidate.x + lineShift);
					fragment.y = clampInt16(lineTop);
					// Spaces between inline runs remain part of the background;
					// collapsible spaces at the end of the line do not.
					const bool endsLine = candidate.itemIndex == j - (endedWithBreak ? 2 : 1);
					fragment.width = clampInt16(std::max(0, candidate.width - (endsLine ? candidate.trailingSpace : 0)));
					fragment.height = clampInt16(candidate.height);
					fragment.contextNode = static_cast<std::int16_t>(parentId);
					fragment.valid = fragment.width > 0 && fragment.height > 0;
				}
			}
#endif

			if (baseline + lineDescent > flowBottom) flowBottom = baseline + lineDescent;
			if (lineTop + lineCross > flowBottom) flowBottom = lineTop + lineCross;

			// This line box, and the ones a wrapped run fills before the line its
			// last line shares with what follows (or, after a forced break, keeps).
			flowLineCount_ += 1 + (wrapIdx >= 0 ? wrapSpans - 2 + (wrapEndsWithBreak ? 1 : 0) : 0);
			if (wrapIdx >= 0) {
				Node &run = nodes[children_[wrapIdx]];
				const int runBaseline = run.layout.y + childBaseline(run);
				inheritedAscent = run.computedStyle().margin[0] + childBaseline(run);
				inheritedDescent = runLineDescent(run, wrapAdvance);
				// The run's next line starts below this whole line box, which items
				// deeper than the run's own line make deeper.
				const int wrapDrop = std::max(0, lineDescent - inheritedDescent);
				if (wrapDrop > 0 && wrapRun >= 0) {
					ensureRareData(wrapRun).wrapDrop = clampInt16(wrapDrop);
					nodes[wrapRun].layout.height = clampLayoutExtent(nodes[wrapRun].layout.height + wrapDrop);
					if (children_[wrapIdx] != wrapRun) run.layout.height = clampLayoutExtent(run.layout.height + wrapDrop);
				}
				continuedBaseline = runBaseline + (wrapSpans - 1) * wrapAdvance + wrapDrop;
				penStart = run.computedStyle().margin[3] + wrapLastWidth + run.computedStyle().margin[1];
				continuing = true;
				continuedRun = wrapRun;
				continuedItem = children_[wrapIdx];
				if (trailingWrappedStaticBoundary) {
					std::vector<int> trailingStaticChildren;
					captureStaticBoundary(childCount_, penStart, trailingStaticChildren, true);
					for (int id : trailingStaticChildren) {
						auto &position = ensureRareData(id).inlineStaticPosition;
						position.y = clampInt16(continuedBaseline - inheritedAscent);
						position.lineHeight = 0;
						position.valid = true;
					}
				}
				if (continuedBaseline + inheritedDescent > flowBottom)
					flowBottom = continuedBaseline + inheritedDescent;
				if (penStart > maxLineWidth) maxLineWidth = penStart;
				// A run that ends with a forced break leaves its last line box to itself.
				if (wrapEndsWithBreak) {
					lineTop = continuedBaseline + inheritedDescent + gapStyle;
					penStart = 0;
					continuing = false;
					inheritedAscent = 0;
					inheritedDescent = 0;
				}
			} else {
				lineTop = baseline + lineDescent + gapStyle;
				penStart = 0;
				continuing = false;
				inheritedAscent = 0;
				inheritedDescent = 0;
			}
			if (j >= childCount_ && endedWithBreak) {
				std::vector<int> trailingStaticChildren;
				captureStaticBoundary(childCount_, 0, trailingStaticChildren, true);
				for (int id : trailingStaticChildren) {
					auto &position = ensureRareData(id).inlineStaticPosition;
					position.y = clampInt16(lineTop);
					position.lineHeight = 0;
					position.valid = true;
				}
			}

			// A line box that took no item and inherited no run tail would spin. The
			// scan only produces that for an item wider than the whole box, so place
			// it anyway. A continuation line legitimately ends empty — its content is
			// the run's last line — and the item that did not fit opens the next one.
			if (j == i && !lineIsContinuation) j = i + 1;
			i = j;
		}
		// A run wrapped by the last item ends in a line no item opens.
		if (continuing) ++flowLineCount_;
		if (childCount_ == 0 && !staticBoundaries.empty()) {
			std::vector<int> emptyStaticChildren;
			captureStaticBoundary(0, 0, emptyStaticChildren);
			for (int id : emptyStaticChildren) {
				auto &position = ensureRareData(id).inlineStaticPosition;
				position.y = clampInt16(contentTop);
				position.lineHeight = 0;
				position.valid = true;
			}
		}

#if GEA_CSS_FIRST_LINE
		if (styledFirstLine >= 0 && (firstLineWrapped || firstLineEnd != styledFirstLine + 1)) {
			firstLineStylesRejected_ = true;
			const InlineFlowExtent again = layoutInlineFlowAt(autosize, anonymous, breakWidth, balanceItems, forcedBreak);
			firstLineStylesRejected_ = false;
			return again;
		}
#endif
		if (childCount_ > 1 && contentW > 0) {
			int hostWidth = 0, hostHeight = 0;
			if (gea_host_measure_inline_paragraph(parentId, contentW, &hostWidth, &hostHeight) && hostHeight > 0)
				flowBottom = contentTop + hostHeight;
		}
		const InlineFlowExtent extent{maxLineWidth, std::max(0, flowBottom - contentTop), firstLineHeight};
		if (!autosize) return extent;
		// Same rules as autosizeParent: a scroll container keeps the size it was
		// given on its scrolling axis so its overflow becomes scroll range.
		const int flowHeight = flowBottom - contentTop;
		const bool keepScrollHeight = scrollsOverflowY(node_.computedStyle()) && node_.layout.height > 0;
		const bool keepScrollWidth = !intrinsicWidthConstraint(node_) && scrollsOverflowX(node_.computedStyle()) && node_.layout.width > 0;
		if (!hasExplicitHeight(node_) && !keepScrollHeight) {
			const int height = (flowHeight < 0 ? 0 : flowHeight) + boxInset(node_.computedStyle(), 0) + boxInset(node_.computedStyle(), 2);
			node_.layout.height = clampLayoutExtent(clampLayoutSize(node_, height, false));
		}
		if (!hasExplicitWidth(node_) && !keepScrollWidth) {
			const int width = maxLineWidth + boxInset(node_.computedStyle(), 1) + boxInset(node_.computedStyle(), 3);
			node_.layout.width = clampLayoutExtent(clampLayoutSize(node_, width, true));
			// A widened sole run spans the box's final content width instead, so
			// its extent does not hold the box at the width it was offered.
			const int content = node_.layout.width - boxInsets(node_.computedStyle(), true);
			for (const WidenedRun &run : widenedRuns_)
				nodes[run.id].layout.width = clampLayoutExtent(std::max(run.natural, content + run.extra));
		}
		return extent;
	}

	// A text run whose line breaking this engine owns, and which therefore flows
	// into the block's line boxes instead of occupying one whole. An author-sized
	// or nowrap run keeps its own box.
	static bool isFragmentableRun(const Node &n)
	{
		// pre text flows only across its preserved newlines; one line of it stays whole.
		return n.type == NodeType::Text && !n.text.empty() && n.computedStyle().white_space != 1 &&
		       (n.computedStyle().white_space != 2 || n.text.find('\n') != std::string::npos) &&
		       n.computedStyle().width == kUnset && n.computedStyle().width_percent == kUnset;
	}

	// True when nothing about `n`'s BOX is visible — no background, border, shadow,
	// transform or blur. Such a wrapper can take whatever geometry inline flow finds
	// convenient, because only its content is ever painted.
	static bool paintsNoBox(const Node &n)
	{
		if (n.computedStyle().has_bg) return false;
		return paintsNoBoxBesidesBackgroundColor(n);
	}

	// paintsNoBox, leaving the background colour out of it.
	static bool paintsNoBoxBesidesBackgroundColor(const Node &n)
	{
		if (hasAnyBorder(n.computedStyle())) return false;
#if GEA_EMBEDDED_RARE_STYLE_INLINE
		const RareStyle &r = rstyle(n.computedStyle());
		if (r.translate_present || r.transform_present || r.rotate_present || r.scale_present || r.filter_present ||
		    r.transform_rotate || r.transform_rotate_x || r.transform_rotate_y ||
		    composedTranslateX(r) || composedTranslateY(r) || composedTranslateZ(r) ||
		    composedTranslateXPercent(r) || composedTranslateYPercent(r) ||
		    r.transform_scale_x != 1000 || r.transform_scale_y != 1000 || r.transform_scale_z != 1000 || r.perspective ||
		    r.box_shadow_alpha || r.filter_blur_radius)
			return false;
#else
		// No rare-style record at all: no transform, shadow, gradient or filter was
		// ever set on this node.
		if (n.computedStyle().rare_style >= 0) return false;
#endif
		return true;
	}

	// True when the box paints nothing, or nothing but a plain background colour.
	// A background never moves anything in CSS, so it must not decide whether a
	// <span> joins its paragraph's line boxes. TextRenderer::record paints that
	// colour once per line the wrapped run lands on, which is what CSS paints for
	// an inline box split across lines. A gradient, a rounded corner, a shadow or
	// a transform has no per-line painting here yet, so it keeps the span a box.
	static bool paintsOnlyLineBackground(const Node &n)
	{
		const ComputedStyle &s = n.computedStyle();
		if (!s.has_bg) return paintsNoBox(n);
		if (styleHasBackgroundImage(s)) return false;
		for (int r = 0; r < 4; r++) {
			if (s.border_radius[GEA_CSS_RADIUS_INDEX(r)] != 0) return false;
			if (s.border_radius_percent[GEA_CSS_RADIUS_INDEX(r)] != kUnset) return false;
		}
		if (StyleValues::backgroundClip(s, rstyle(s).bg_image_layer_count - 1) == 3) return false;
		return paintsNoBoxBesidesBackgroundColor(n);
	}

	// A <span> that only wraps text is TRANSPARENT to inline flow: CSS breaks lines
	// inside it exactly as if its content sat directly in the paragraph, which is
	// why `<p>… <span>score value</span> …</p>` may put "score" on one line and
	// "value" on the next. Returns that inner run, or -1 when the wrapper has a box
	// a reader could see, or holds anything other than one plain text run.
	static int transparentInlineRun(const Node &wrapper)
	{
		if (wrapper.type != NodeType::View) return -1;
		if (!paintsOnlyLineBackground(wrapper)) return -1;
		if (boxInset(wrapper.computedStyle(), 0) || boxInset(wrapper.computedStyle(), 1) || boxInset(wrapper.computedStyle(), 2) ||
		    boxInset(wrapper.computedStyle(), 3))
			return -1;
		if (hasExplicitWidth(wrapper) || hasExplicitHeight(wrapper)) return -1;
		if (wrapper.computedStyle().min_width > 0 || wrapper.computedStyle().min_height > 0) return -1;
		if (wrapper.computedStyle().max_width != kUnset || wrapper.computedStyle().max_height != kUnset) return -1;
		if (overflowX(wrapper.computedStyle()) || overflowY(wrapper.computedStyle())) return -1;
		if (wrapper.computedStyle().align_self >= 0 || wrapper.computedStyle().flex > 0 ||
		    hasFlexBasis(wrapper))
			return -1;
		const Node *nodes = Tree::instance().nodes();
		int run = -1;
		for (int c = wrapper.first_child; c >= 0; c = nodes[c].next_sibling) {
			const Node &child = nodes[c];
			if (isLayoutExcluded(child) || isOutOfFlowPosition(child.computedStyle().position)) continue;
			if (run >= 0) return -1;  // more than one in-flow child
			if (child.type != NodeType::Text) return -1;
			if (child.computedStyle().margin[0] || child.computedStyle().margin[1] || child.computedStyle().margin[2] ||
			    child.computedStyle().margin[3])
				return -1;
			if (!isFragmentableRun(child)) return -1;
			run = c;
		}
		return run;
	}

	// The text node at an inline item's start or end, found through inline
	// boxes, or -1 for an atomic inline box.
	static int edgeTextRun(const Node &item, bool last)
	{
		const Node *nodes = Tree::instance().nodes();
		const Node *n = &item;
		while (n->type == NodeType::View) {
			if (!inlineBoxView(*n) || isLineBreak(*n)) return -1;
			int c = last ? n->last_child : n->first_child;
			while (c >= 0 && (isDisplayNone(nodes[c].computedStyle()) || isOutOfFlowPosition(nodes[c].computedStyle().position) || nodes[c].computedStyle().float_side))
				c = last ? nodes[c].prev_sibling : nodes[c].next_sibling;
			if (c < 0) return -1;
			n = &nodes[c];
		}
		return static_cast<int>(n - nodes);
	}

	static bool wrapsLines(const Node &text) { return text.computedStyle().white_space == 0 || text.computedStyle().white_space >= 3; }
	static bool collapsesSpaces(const Node &text) { return text.computedStyle().white_space == 0 || text.computedStyle().white_space == 1 || text.computedStyle().white_space == 4; }
	static bool collapsibleSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

	// Collapsible spaces hang at the end of a line; they never start another.
	static bool collapsibleSpaceOnly(const Node &item)
	{
		return item.type == NodeType::Text && (item.computedStyle().white_space == 0 || item.computedStyle().white_space == 1) &&
		       item.text.find_first_not_of(" \t\r\n\f") == std::string::npos;
	}

	// Soft wrap opportunities at an item's edges. Text only offers one at a
	// space its white-space lets wrap; atomic inline boxes always do.
	static bool leadingSoftWrap(const Node &item)
	{
		const int run = edgeTextRun(item, false);
		if (run < 0) return true;
		const Node &text = Tree::instance().nodes()[run];
		return !text.text.empty() && collapsibleSpace(text.text.str().front()) && wrapsLines(text);
	}

	static bool trailingSoftWrap(const Node &item)
	{
		const int run = edgeTextRun(item, true);
		if (run < 0) return true;
		const Node &text = Tree::instance().nodes()[run];
		return !text.text.empty() && collapsibleSpace(text.text.str().back()) && wrapsLines(text);
	}

	// A collapsible space that opens an atomic text item is removed at the
	// start of a line, and collapses into one that ends the text before it.
	// The item keeps its box and draws over that space; this is how far it
	// moves back.
	int collapsedLead(const Node *nodes, int k, bool lineStart) const
	{
		const Node &item = nodes[children_[k]];
		if (item.type != NodeType::Text || isFragmentableRun(item) || item.text.empty() ||
		    !collapsibleSpace(item.text.str().front()) || !collapsesSpaces(item)) return 0;
		if (!lineStart) {
			const int before = k > 0 ? edgeTextRun(nodes[children_[k - 1]], true) : -1;
			if (before < 0) return 0;
			const Node &previous = nodes[before];
			if (previous.text.empty() || !collapsibleSpace(previous.text.str().back()) || !collapsesSpaces(previous)) return 0;
		}
		return TextRenderer::measureWidth(" ", item.computedStyle().font_id, item.computedStyle().font_size);
	}

	// Width of children_[j] and of the items after it that no soft wrap
	// opportunity separates from it; a text run that follows adds its first word.
	int gluedWidth(const Node *nodes, int j, bool lineStart) const
	{
		int width = 0;
		for (int k = j; k < childCount_; ++k) {
			const Node &item = nodes[children_[k]];
			if (k > j && (isLineBreak(item) || trailingSoftWrap(nodes[children_[k - 1]]) || leadingSoftWrap(item))) break;
			const int inner = isFragmentableRun(item) ? -1 : transparentInlineRun(item);
			if (k > j && (isFragmentableRun(item) || inner >= 0)) {
				width += item.computedStyle().margin[3] + TextRenderer::firstUnbreakableWidth(inner >= 0 ? nodes[inner] : item);
				break;
			}
			width += item.layout.width + item.computedStyle().margin[1] + item.computedStyle().margin[3] - collapsedLead(nodes, k, lineStart && k == j);
		}
		return width;
	}

	// Width of the items after children_[j] that no soft wrap opportunity
	// separates from it: the rest of the word it ends, which shares its line.
	int gluedAfter(const Node *nodes, int j) const
	{
		int width = 0;
		for (int k = j + 1; k < childCount_; ++k) {
			const Node &item = nodes[children_[k]];
			if (isLineBreak(item) || trailingSoftWrap(nodes[children_[k - 1]]) || leadingSoftWrap(item)) break;
			const int inner = isFragmentableRun(item) ? -1 : transparentInlineRun(item);
			if (isFragmentableRun(item) || inner >= 0) {
				const int word = TextRenderer::firstUnbreakableWidth(inner >= 0 ? nodes[inner] : item);
				width += item.computedStyle().margin[3] + word;
				if (word < item.layout.width) break;
				continue;
			}
			width += item.layout.width + item.computedStyle().margin[1] + item.computedStyle().margin[3];
		}
		return width;
	}

	// Distance from ONE of a run's line baselines to the bottom of that line box,
	// including the run's own bottom padding/margin (which only the last line
	// actually carries — the others are flush, so this is the taller, safe value).
	int runLineDescent(const Node &n, int lineAdvance) const
	{
		const int ascender = childBaseline(n) - boxInset(n.computedStyle(), 0);
		const int descent = lineAdvance - ascender + boxInset(n.computedStyle(), 2) + n.computedStyle().margin[2];
		return descent < 0 ? 0 : descent;
	}

	static bool endsWithCollapsibleSpace(const Node &item)
	{
		const int run = edgeTextRun(item, true);
		if (run < 0) return false;
		const Node &text = Tree::instance().nodes()[run];
		return !text.text.empty() && collapsibleSpace(text.text.str().back()) && collapsesSpaces(text);
	}

	// The collapsible space that ends a line item hangs past the line's end.
	static int hangingSpace(const Node &item)
	{
		const int run = edgeTextRun(item, true);
		if (run < 0) return 0;
		const Node &text = Tree::instance().nodes()[run];
		if (text.text.empty() || !collapsibleSpace(text.text.str().back()) || !collapsesSpaces(text)) return 0;
		return TextRenderer::measureWidth(" ", text.computedStyle().font_id, text.computedStyle().font_size);
	}

	void placeLineItems(Node *nodes, int from, int to, int contentLeft, int contentW, int lineTop,
	                    int lineCross, int baseline, int penStart, bool ownsLineStart, int lineShift = 0, bool lineAligned = false)
	{
		const int contentEnd = to > from && isLineBreak(nodes[children_[to - 1]]) ? to - 1 : to;
		const bool soleRun =
		    ownsLineStart && (contentEnd - from) == 1 && nodes[children_[from]].type == NodeType::Text;
		// Inline layout establishes the text baseline even for a sole run.
		// Painting must not replace it with an ink-centred baseline depending
		// on whether the source happens to contain leading whitespace.
		int pen = penStart;
		for (int k = from; k < to; k++) {
			const int child = children_[k];
			Node &cn = nodes[child];
			const int marginL = cn.computedStyle().margin[3];
			const int marginR = cn.computedStyle().margin[1];
			const int gap = pen > 0 ? mainGap_ : 0;
			int lead = 0;

			if (cn.layout.inline_indent > 0) {
				// A wrapped continuation keeps a full-width box at the block's left
				// edge; its indent is what carries the pen it started from.
				cn.layout.x = clampInt16(contentLeft + marginL);
			} else {
				lead = collapsedLead(nodes, k, pen == 0 && ownsLineStart);
				cn.layout.x = clampInt16(contentLeft + lineShift + pen + gap + marginL - lead);
				pen -= lead;
			}
			pen += gap + marginL + cn.layout.width + marginR;

			if (soleRun && cn.type == NodeType::Text && !hasExplicitWidth(cn)) {
				// text-align needs a box as wide as the line box to align inside.
				// A removed leading space sits before that box's content edge.
				const int full = contentW - marginL - marginR + lead;
				if (full > cn.layout.width) {
					widenedRuns_.push_back({child, cn.layout.width, full - contentW});
					cn.layout.width = clampLayoutExtent(full);
				}
			}

			// A contentless inline box spans its font's content area, which its
			// own pass sized (autosizeEmptyNode). A line without content is
			// zero-height (CSS 2.2 9.4.2): on one the box starts at its top.
			int y = baseline - (lineCross == 0 && contentlessInlineBox(cn) ? 0 : childBaseline(cn));
			if (cn.computedStyle().vertical_align == 1) y = lineTop + cn.computedStyle().margin[0];
			else if (cn.computedStyle().vertical_align == 2) y = lineTop + lineCross - cn.layout.height - cn.computedStyle().margin[2];
			else y += verticalAlignShift(cn);
			const int align = usedAlignment(crossAlignFor(cn), lineCross - cn.layout.height - cn.computedStyle().margin[0] - cn.computedStyle().margin[2]);
			if (align != 5) {
				const int crossBefore = cn.computedStyle().margin[0];
				const int crossAfter = cn.computedStyle().margin[2];
				const int crossTotal = cn.layout.height + crossBefore + crossAfter;
				y = lineTop + crossBefore;
				if (align == 1) y += (lineCross - crossTotal) / 2;
				else if (align == 2) y += lineCross - crossTotal;
				else if (align == 0 && !hasExplicitHeight(cn) && !isIntrinsicSizeExpression(cn.computedStyle().height_expression)) {
					cn.layout.height = clampLayoutExtent(lineCross - crossBefore - crossAfter);
					engine_.repositionChildren(child);
				}
			}
			cn.layout.y = clampInt16(y);
			const uint8_t placed = lineAligned ? 3 : 1;
			cn.render.inline_baseline = placed;
			// An inline wrapper (<span>text</span>) contributes its CHILD's glyphs to
			// this line box, so the flag has to reach the node that actually draws.
			// An atomic inline box (inline-flex) lays out its own children.
			if (cn.type == NodeType::View && !isAtomicInline(cn.computedStyle())) {
				for (int c = cn.first_child; c >= 0; c = nodes[c].next_sibling)
					if (nodes[c].type == NodeType::Text) nodes[c].render.inline_baseline = placed;
			}
		}
	}

	void expandCrossSizes(int lineCount, bool onlyIfDefinite)
	{
		const bool hasDefiniteCross = isRow_ ? hasExplicitHeight(node_) : hasExplicitWidth(node_);
		const bool wrappingFlex = node_.computedStyle().display == kDisplayFlex && node_.computedStyle().flex_wrap;
		if (onlyIfDefinite && !hasDefiniteCross) {
			// A single flex line's intrinsic cross size still obeys the
			// container's min/max cross size (Flexbox 9.4, step 8).
			if (node_.computedStyle().display == kDisplayFlex && lineCount == 1 && !wrappingFlex) {
				const int insets = boxInsets(node_.computedStyle(), !isRow_);
				lines_[0].crossSize = std::max(0, clampLayoutSize(node_, lines_[0].crossSize + insets, !isRow_) - insets);
			}
			return;
		}

		const int crossAvail = isRow_ ? padHeight_ : padWidth_;
		if (lineCount == 1 && !wrappingFlex) {
			lines_[0].crossSize = crossAvail;
		} else if (lineCount > 0 && (!wrappingFlex || node_.computedStyle().align_content == 0)) {
			int totalLineCross = 0;
			for (int i = 0; i < lineCount; i++) totalLineCross += lines_[i].crossSize;
			const int extra = crossAvail - totalLineCross - (lineCount - 1) * crossGap_;
			if (extra > 0) {
				// Distribute the integer remainder cumulatively so no pixel is lost.
				for (int i = 0; i < lineCount; i++)
					lines_[i].crossSize += extra * (i + 1) / lineCount - extra * i / lineCount;
			}
		}
	}

	void positionLines(int lineCount)
	{
		Node *nodes = Tree::instance().nodes();
		const bool wrappingFlex = node_.computedStyle().display == kDisplayFlex && node_.computedStyle().flex_wrap;
		const bool definiteCross = isRow_ ? hasExplicitHeight(node_) : hasExplicitWidth(node_);
		bool ratioCrossChanged = false;

		// Free main-axis space is measured against the node's FINAL padded main size
		// (set by autosizeParent before this runs), NOT the available space it was
		// offered. An auto-sized box shrinks to its content, so it has zero free
		// space — distributing `mainAvail_ - content` here would, e.g., center a
		// label using the parent's full width and then leave it stranded once the
		// box shrinks to fit. Reading layout.{width,height} also gives the correct
		// free space when a flex item was GROWN past its content by its parent.
		const int mainBox = isRow_
			? (node_.layout.width - boxInset(node_.computedStyle(), 1) - boxInset(node_.computedStyle(), 3))
			: (node_.layout.height - boxInset(node_.computedStyle(), 0) - boxInset(node_.computedStyle(), 2));
		const int mainContentBox = mainBox < 0 ? 0 : mainBox;

		for (int lineIndex = 0; lineIndex < lineCount; lineIndex++) {
			FlexLine &line = lines_[lineIndex];
			int remaining = mainContentBox - line.mainSize;
			textReflowed_ = false;

			const int totalGrow = totalFlexGrowForLine(line, nodes);
			if (remaining > 0 && totalGrow > 0) {
				growFlexChildren(line, nodes, totalGrow, remaining);
				remaining = 0;
			} else if (remaining < 0) {
				// A container that scrolls along the main axis lets overflowing content
				// stay at its natural size and become scroll range instead of being
				// flex-shrunk to fit. Without this, a scrollable column (typography
				// specimen page) compresses every section into the viewport —
				// scroll_content_height never exceeds height and the page can't scroll.
				// (CSS floors shrink at min-content, which for stacked text is its
				// natural size; this engine has no min-content plumbing, so the scroll
				// container skips main-axis shrink entirely — the pre-flex-shrink
				// behavior for scrollable boxes.)
				const bool mainAxisScrolls =
					isRow_ ? scrollsOverflowX(node_.computedStyle()) : scrollsOverflowY(node_.computedStyle());
				if (!mainAxisScrolls) {
					const int totalShrink = totalFlexShrinkForLine(line, nodes);
					if (totalShrink > 0) {
						shrinkFlexChildren(line, nodes, totalShrink, remaining);
						remaining = 0;
					}
				}
			} else if (totalGrow > 0) {
				// Free space is exactly zero, so no resize call runs — but the
				// flex items were zeroed for measurement (applyFlexBasis) and no
				// longer reposition there; give the still-zeroed ones their one
				// subtree layout at the final (zero) size.
				for (int i = 0; i < line.count; i++) {
					const int child = children_[line.start + i];
					Node &childNode = nodes[child];
					if (childNode.computedStyle().flex <= 0) continue;
					const int mainSize = isRow_ ? childNode.layout.width : childNode.layout.height;
					if (mainSize == 0) {
						if (isRow_ && childNode.type == NodeType::Text) {
							if (!zeroBasisGrowItem(childNode)) continue;
							childNode.layout.width = clampInt16(clampFlexMainSize(childNode, textAutomaticMinimum(childNode)));
							reflowFlexedText(child, childNode, false);
							continue;
						}
						const int floor = automaticMinimumMainSize(childNode);
						if (floor > 0) (isRow_ ? childNode.layout.width : childNode.layout.height) = clampLayoutExtent(floor);
						engine_.repositionChildren(child);
					}
				}
			}
			bool hasRatio = false;
			int measuredCross = 0;
			for (int i = 0; i < line.count; ++i) {
				const Node &child = nodes[children_[line.start + i]];
				hasRatio |= preferredRatio(child) > 0;
				measuredCross = std::max(measuredCross, isRow_ ? child.layout.height + child.computedStyle().margin[0] + child.computedStyle().margin[2]
				                                                    : child.layout.width + child.computedStyle().margin[1] + child.computedStyle().margin[3]);
			}
			// A re-wrapped text item changes the line's cross size the same way. Only
			// while this container sizes itself from content: in an assigned pass the
			// parent already owns its cross size and has placed its siblings.
			if (node_.computedStyle().display == kDisplayFlex && (hasRatio || (textReflowed_ && !assignedSize_)) && !definiteCross) {
				line.crossSize = std::max(line.strutSize, baselineCrossSize(line.start, line.count, measuredCross));
				ratioCrossChanged = true;
			}
		}
		// Resolve all flexed sizes before cross-axis placement: a changed ratio
		// height affects following lines and reversed line order as well.
		if (ratioCrossChanged) {
			expandCrossSizes(lineCount, true);
			layout_extent_t &cross = isRow_ ? node_.layout.height : node_.layout.width;
			cross = clampLayoutExtent(clampLayoutSize(node_, totalCrossSize(lineCount) + boxInsets(node_.computedStyle(), !isRow_), !isRow_));
		}
		int crossOffset = boxInset(node_.computedStyle(), isRow_ ? 0 : 3);
		const int crossBox = (isRow_ ? node_.layout.height : node_.layout.width) - boxInsets(node_.computedStyle(), !isRow_);
		const int crossFree = crossBox - totalCrossSize(lineCount);
		for (int lineIndex = 0; lineIndex < lineCount; ++lineIndex) {
			FlexLine &line = lines_[lineIndex];
			int occupied = std::max(0, line.count - 1) * mainGap_;
			for (int i = 0; i < line.count; ++i) {
				const Node &child = nodes[children_[line.start + i]];
				occupied += isRow_ ? child.layout.width + child.computedStyle().margin[1] + child.computedStyle().margin[3]
				                   : child.layout.height + child.computedStyle().margin[0] + child.computedStyle().margin[2];
			}
			int remaining = mainContentBox - occupied;
			const int mainAlignment = usedAlignment(node_.computedStyle().justify_content, remaining, node_.computedStyle().flex_direction_explicit && node_.computedStyle().flex_direction >= 2);
			if (remaining < 0 && mainAlignment != 1 && mainAlignment != 2) remaining = 0;

			int mainOffset = isRow_ ? boxInset(node_.computedStyle(), 3) : boxInset(node_.computedStyle(), 0);
			int autoCount = 0;
			for (int i = 0; i < line.count; ++i) {
				const auto mask = nodes[children_[line.start + i]].computedStyle().margin_auto;
				autoCount += isRow_ ? !!(mask & 2) + !!(mask & 8) : !!(mask & 1) + !!(mask & 4);
			}
			const int autoSpace = autoCount && remaining > 0 ? remaining : 0;
			if (!isDistributedAlignment(node_.computedStyle().justify_content))
				applyJustifyContent(autoSpace ? 0 : remaining, &mainOffset);
			const int lineOffset = wrappingFlex ? crossAlignmentOffset(lineIndex, lineCount, crossFree) : 0;
			positionLineChildren(line, nodes, mainOffset, crossOffset + lineOffset, autoSpace, autoCount, autoSpace ? 0 : remaining);
			crossOffset += line.crossSize + crossGap_;
		}
	}

	int crossAlignmentOffset(int index, int count, int free) const
	{
#if GEA_CSS_FLEX_WRAP
        const bool wrapReversed = (node_.computedStyle().flex_wrap & 3) == 2;
#else
        constexpr bool wrapReversed = false;
#endif
		// A wrapping container is multi-line even when only one line is occupied.
		// Distributed alignments fall back to start/center for overflowing lines.
		switch (usedAlignment(node_.computedStyle().align_content, free, wrapReversed)) {
		case 1: return free / 2;
		case 2: return free;
		case 3:
		case 4:
		case kAlignSpaceEvenly: return distributedAlignmentOffset(node_.computedStyle().align_content, free, index, count);
		default: return 0;
		}
	}

	void autosizeParent(int lineCount)
	{
		// A scroll container keeps the size its parent already gave it (flex grow,
		// stretch, or a definite parent box in `layout.{height,width}` from
		// prepareOwnSize) instead of auto-growing to its content on the scrolling
		// axis. Otherwise scroll_content_{height,width} == layout.{height,width},
		// scrollMax is 0, and the container never scrolls. This matches CSS:
		// overflow:scroll/auto clips/scrolls its overflow, it does not expand to
		// fit content. Guarded on a positive assigned size so an unsized scroll
		// container still autosizes as before.
		const bool keepScrollHeight = scrollsOverflowY(node_.computedStyle()) && node_.layout.height > 0;
		const bool keepScrollWidth = !intrinsicWidthConstraint(node_) && scrollsOverflowX(node_.computedStyle()) && node_.layout.width > 0;

		if (!hasExplicitHeight(node_) && !keepScrollHeight) {
			const int height = (isRow_ ? totalCrossSize(lineCount) : maxMainSize(lineCount)) + boxInset(node_.computedStyle(), 0) + boxInset(node_.computedStyle(), 2);
			node_.layout.height = clampLayoutSize(node_, height, false);
		}

		// A document's root element is block-level in the initial containing
		// block, so its automatic width fills it whatever its display (CSS 2.2
		// 10.3.3). A native root sizes to its content.
		const bool fillsRoot = node_.parent < 0 && std::strcmp(tagFromId(node_.tag_id), "html") == 0;
		if (!hasExplicitWidth(node_) && !keepScrollWidth && !fillsRoot) {
			int width = (isRow_ ? maxMainSize(lineCount) : totalCrossSize(lineCount)) + boxInset(node_.computedStyle(), 1) + boxInset(node_.computedStyle(), 3);
			// A row whose width is definite (stretched by its parent, or a block
			// filling its containing block) is that wide while it measures too,
			// so items growing from a zero basis flex, wrap and take their
			// heights at their final widths; shrinking it to its content here
			// hands the parent a height measured at other widths.
			if (isRow_ && node_.computedStyle().display == kDisplayFlex && !LayoutEngine::isInlineLevelNode(node_) &&
			    flexPercentageBasis() >= 0 && hasZeroBasisGrowItem())
				width = std::max(width, mainAvail_ + boxInset(node_.computedStyle(), 1) + boxInset(node_.computedStyle(), 3));
			node_.layout.width = clampLayoutSize(node_, width, true);
		}
	}

	// A child's first baseline below its border-box top, as its lines place it
	// (grid baseline alignment reads it through a probe pass).
	int firstBaseline(const Node &child) const { return childBaseline(child); }

private:
	int flexWrapLimit() const
	{
		const bool blockAxis = isRow_ == (writingMode(node_) != 0);
		if (!blockAxis || assignedSize_ || (isRow_ ? hasExplicitWidth(node_) : hasExplicitHeight(node_))) return mainAvail_;
		// An automatic block main size grows to fit its items. min-height is
		// a floor, not a wrapping constraint; only a maximum bounds packing.
		if ((isRow_ ? node_.computedStyle().max_width : node_.computedStyle().max_height) == kUnset) return INT_MAX;
		return std::max(0, clampLayoutSize(node_, INT16_MAX, isRow_) - boxInsets(node_.computedStyle(), isRow_));
	}

	int buildCollapsedLines(const std::vector<int> &struts)
	{
		Node *nodes = Tree::instance().nodes();
		std::vector<int> balancedEnds;
		if (node_.computedStyle().flex_wrap & 4) {
			std::vector<int> sizes;
			int total = 0;
			for (int i = 0; i < childCount_; ++i) {
				if (struts[i] >= 0) continue;
				const Node &child = nodes[children_[i]];
				const int size = isRow_ ? child.layout.width + child.computedStyle().margin[1] + child.computedStyle().margin[3]
				                        : child.layout.height + child.computedStyle().margin[0] + child.computedStyle().margin[2];
				total += std::max(0, size) + (sizes.empty() ? 0 : mainGap_);
				sizes.push_back(size);
			}
			const int available = std::min(total, flexWrapLimit());
			balancedEnds = balancedFlexLineEnds(sizes, available, mainGap_, (GEA_CSS_FLEX_LINE_COUNT ? rstyle(node_.computedStyle()).flex_line_count : 1));
		}
		int lineCount = 0, start = 0, written = 0, main = 0, cross = 0, strut = 0;
		auto finish = [&] {
			appendLine(lineCount, start, written - start, main, std::max(cross, strut));
			lines_[lineCount - 1].strutSize = strut;
			start = written; main = cross = strut = 0;
		};
		for (int i = 0; i < childCount_; ++i) {
			const int id = children_[i];
			Node &child = nodes[id];
			if (struts[i] >= 0) {
				strut = std::max(strut, struts[i]);
				// The strut belongs to the line, not to a rendered child box.
				child.layout.x = child.layout.y = child.layout.width = child.layout.height = 0;
				continue;
			}
			const int childMain = isRow_ ? child.layout.width + child.computedStyle().margin[1] + child.computedStyle().margin[3]
			                              : child.layout.height + child.computedStyle().margin[0] + child.computedStyle().margin[2];
			const int childCross = isRow_ ? child.layout.height + child.computedStyle().margin[0] + child.computedStyle().margin[2]
			                               : child.layout.width + child.computedStyle().margin[1] + child.computedStyle().margin[3];
			const bool wrap = !balancedEnds.empty() ? written == balancedEnds[lineCount]
			                                        : node_.computedStyle().flex_wrap && main + mainGap_ + childMain > flexWrapLimit();
			if (written > start && wrap) finish();
			main += childMain + (written > start ? mainGap_ : 0);
			cross = std::max(cross, childCross);
			if (measuredWidths_) measuredWidths_[written] = measuredWidths_[i];
			children_[written++] = id;
		}
		finish();
		childCount_ = written;
		return lineCount;
	}

	int buildBalancedLines()
	{
		Node *nodes = Tree::instance().nodes();
		std::vector<int> sizes(childCount_);
		int total = 0;
		for (int i = 0; i < childCount_; ++i) {
			const Node &child = nodes[children_[i]];
			sizes[i] = isRow_ ? child.layout.width + child.computedStyle().margin[1] + child.computedStyle().margin[3]
			                  : child.layout.height + child.computedStyle().margin[0] + child.computedStyle().margin[2];
			total += std::max(0, sizes[i]) + (i ? mainGap_ : 0);
		}
		// An unconstrained automatic block main size is content-based; the
		// viewport height must not manufacture additional columns.
		const int available = std::min(total, flexWrapLimit());
		const auto ends = balancedFlexLineEnds(sizes, available, mainGap_, (GEA_CSS_FLEX_LINE_COUNT ? rstyle(node_.computedStyle()).flex_line_count : 1));
		int start = 0, count = 0;
		for (const int end : ends) {
			int main = 0, cross = 0;
			for (int i = start; i < end; ++i) {
				const Node &child = nodes[children_[i]];
				main += sizes[i] + (i > start ? mainGap_ : 0);
				cross = std::max(cross, isRow_ ? child.layout.height + child.computedStyle().margin[0] + child.computedStyle().margin[2]
				                             : child.layout.width + child.computedStyle().margin[1] + child.computedStyle().margin[3]);
			}
			appendLine(count, start, end - start, main, cross);
			start = end;
		}
		return count;
	}

	// Constant for the pass (node_, axis and assignedSize_ are fixed), but asked
	// per item and the stretch walk climbs ancestors: resolve it once.
	int flexPercentageBasis() const
	{
		if (percentageBasis_ == kUnresolvedBasis) percentageBasis_ = resolveFlexPercentageBasis();
		return percentageBasis_;
	}

	int resolveFlexPercentageBasis() const
	{
		if (isRow_ ? hasExplicitWidth(node_) : hasExplicitHeight(node_)) return mainAvail_;
		// A normal block's automatic inline size fills its containing block.
		// Intrinsic measurements and automatic block sizes remain indefinite.
		if (isRow_ && !intrinsicWidthConstraint(node_) && !node_.computedStyle().float_side &&
		    !isIntrinsicSizeExpression(node_.computedStyle().width_expression) &&
		    (node_.parent < 0 || Tree::instance().nodes()[node_.parent].computedStyle().display != kDisplayFlex)) return mainAvail_;
		if (node_.parent >= 0) {
			const Node &parent = Tree::instance().nodes()[node_.parent];
			if (parent.computedStyle().display == kDisplayFlex) {
				const bool parentRow = flexRowDirection(parent.computedStyle()) != (writingMode(parent) != 0);
				// A definite stretched cross size is known before the parent places
				// anything, so the measuring pass already resolves against it; the
				// item's height there is the one the parent stacks. A main-axis
				// size is final only once the parent has flexed it.
				if (isRow_ != parentRow ? definiteStretchedSize(node_, isRow_)
				                       : assignedSize_ && (isRow_ ? hasExplicitWidth(parent) : hasExplicitHeight(parent))) return mainAvail_;
			}
		}
		return -1;
	}

	bool hasZeroBasisGrowItem() const
	{
		Node *nodes = Tree::instance().nodes();
		for (int i = 0; i < childCount_; ++i)
			if (zeroBasisGrowItem(nodes[children_[i]])) return true;
		return false;
	}

	// True when applyFlexBasis zeroed this item: it grows from nothing.
	bool zeroBasisGrowItem(const Node &childNode) const
	{
		if (hasFlexBasis(childNode) || childNode.computedStyle().flex <= 0) return false;
		if (flexPercentageBasis() < 0) return false;
		return !(isRow_ ? hasExplicitWidth(childNode) : hasExplicitHeight(childNode));
	}

	void applyFlexBasis(int index, int child)
	{
		Node &childNode = Tree::instance().nodes()[child];
		// Authored bases were measured on the physical main axis above. Preserve
		// that result, including content sizing for an indefinite percentage.
		if (hasFlexBasis(childNode)) return;
		if (childNode.computedStyle().flex <= 0) return;
		// The shorthand's zero percentage basis resolves to content when the
		// container's main size is indefinite, including auto-height columns.
		if (flexPercentageBasis() < 0) return;
		if (isRow_) {
			if (hasExplicitWidth(childNode)) return;
			if (childNode.type == NodeType::Text) {
				// Keep the width this text just measured (wrapped at mainAvail_):
				// a final width at least this wide keeps every line break, so the
				// grow needs no second measurement (reflowFlexedText).
				if (!measuredWidths_) measuredWidths_ = LayoutScratch::instance().measuredWidthsFor(children_);
				if (measuredWidths_) measuredWidths_[index] = childNode.layout.width;
			}
			if (childNode.layout.width == 0) return;
			childNode.layout.width = 0;
		} else {
			if (hasExplicitHeight(childNode)) return;
			if (childNode.layout.height == 0) return;
			childNode.layout.height = 0;
		}
		// No repositionChildren here: the zeroed main size exists only for
		// buildLines' measurement, and growFlexChildren repositions the item
		// at its grown size moments later — recursively re-laying the subtree
		// at width/height 0 in between was the biggest source of redundant
		// layout work on nested-flex trees. The one case where no grow follows
		// (free space exactly 0) is compensated in positionLines.
	}

	int baselineCrossSize(int start, int count, int crossSize) const
	{
		if (isRow_ && node_.computedStyle().display == kDisplayFlex) {
			for (int alignment : {5, kAlignLastBaseline}) {
				int ascent = 0, descent = 0;
				for (int i = start; i < start + count; ++i) {
					const Node &child = Tree::instance().nodes()[children_[i]];
					if (crossAlignFor(child) != alignment || (child.computedStyle().margin_auto & 5)) continue;
					const int baseline = childBaseline(child, alignment == kAlignLastBaseline);
					ascent = std::max(ascent, child.computedStyle().margin[0] + baseline);
					descent = std::max(descent, child.computedStyle().margin[2] + child.layout.height - baseline);
				}
				crossSize = std::max(crossSize, ascent + descent);
			}
		}
		return crossSize;
	}

	void appendLine(int &lineCount, int start, int count, int mainSize, int crossSize)
	{
		if (lineCount >= (extraLines_.empty() ? kMaxFlexLines : static_cast<int>(extraLines_.size()))) return;
		crossSize = baselineCrossSize(start, count, crossSize);
		lines_[lineCount].start = start;
		lines_[lineCount].count = count;
		lines_[lineCount].mainSize = mainSize;
		lines_[lineCount].crossSize = crossSize;
		lines_[lineCount].strutSize = 0;
		lineCount++;
	}

	int totalFlexGrowForLine(const FlexLine &line, Node *nodes) const
	{
		if (node_.computedStyle().display != kDisplayFlex) return 0;
		int totalFlex = 0;
		for (int i = 0; i < line.count; i++) {
			totalFlex += nodes[children_[line.start + i]].computedStyle().flex;
		}
		return totalFlex;
	}

	int childMainSize(const Node &childNode) const
	{
		return isRow_ ? childNode.layout.width : childNode.layout.height;
	}

	// A text leaf's height IS its wrapped content height: the renderer draws
	// every wrapped line regardless of layout.height, so compressing it on a
	// column's main axis just makes the following sibling overlap the glyphs
	// (CSS floors flex shrink at the item's automatic minimum size — for text,
	// its min-content height). Treat column-axis text as non-shrinkable; the
	// deficit redistributes to shrinkable siblings or becomes overflow.
	bool childMainSizeIsShrinkable(const Node &childNode) const
	{
		if (node_.computedStyle().display != kDisplayFlex) return false;
		if (childNode.computedStyle().flex_shrink <= 0) return false;
		if (!isRow_ && childNode.type == NodeType::Text) return false;
		return true;
	}

	int totalFlexShrinkForLine(const FlexLine &line, Node *nodes) const
	{
		int totalShrink = 0;
		for (int i = 0; i < line.count; i++) {
			const Node &childNode = nodes[children_[line.start + i]];
			if (!childMainSizeIsShrinkable(childNode)) continue;
			const int basis = childMainSize(childNode);
			if (basis <= 0) continue;
			totalShrink += childNode.computedStyle().flex_shrink * basis;
		}
		return totalShrink;
	}

	void growFlexChildren(const FlexLine &line, Node *nodes, int totalGrow, int delta)
	{
		if (totalGrow <= 0 || delta <= 0) return;
		int applied = 0;
		int lastGrow = -1;
		for (int i = 0; i < line.count; i++)
			if (nodes[children_[line.start + i]].computedStyle().flex > 0) lastGrow = i;

		// Shares are cut cumulatively (item i gets its running share minus what
		// the items before it got), so the integer remainder is spread one pixel
		// at a time across the line, as a browser spreads the fraction.
		// Truncating each share and handing the whole remainder to the last item
		// turned 240 `flex: 1` waveform bars into 239 narrow bars and one wide
		// block holding ~14% of the row. The running share is rounded, not
		// floored: every item edge lands on the pixel nearest its exact
		// position, as browsers snap fractional edges (3:1 of 70px is 53/17,
		// not 52/18).
		long long weight = 0;
		for (int i = 0; i <= lastGrow; i++) {
			const int child = children_[line.start + i];
			Node &childNode = nodes[child];
			if (childNode.computedStyle().flex <= 0) continue;
			const long long before = (2LL * delta * weight + totalGrow) / (2LL * totalGrow);
			weight += childNode.computedStyle().flex;
			const long long after = (2LL * delta * weight + totalGrow) / (2LL * totalGrow);
			// The last growing item also takes whatever earlier items could not
			// absorb (a max-width clamp) in the same resize, so its subtree — or
			// its text re-wrap — is laid out once, not twice.
			const int share = static_cast<int>(after - before);
			const int change = i == lastGrow ? std::max(share, delta - applied) : share;
			applied += applyFlexMainSizeDelta(child, childNode, change, line.start + i);
		}
	}

	void shrinkFlexChildren(const FlexLine &line, Node *nodes, int totalShrink, int delta)
	{
		if (totalShrink <= 0 || delta >= 0) return;
		const int magnitude = -delta;
		int applied = 0;
		int lastShrinkChild = -1;

		long shrunkThrough = 0;
		for (int i = 0; i < line.count; i++) {
			const int child = children_[line.start + i];
			Node &childNode = nodes[child];
			if (!childMainSizeIsShrinkable(childNode)) continue;
			const int basis = childMainSize(childNode);
			if (basis <= 0) continue;
			lastShrinkChild = child;
			// Cumulative, like growFlexChildren: the remainder is spread, not dumped.
			const long before = static_cast<long>(magnitude) * shrunkThrough / totalShrink;
			shrunkThrough += static_cast<long>(childNode.computedStyle().flex_shrink) * basis;
			const int change = static_cast<int>(static_cast<long>(magnitude) * shrunkThrough / totalShrink - before);
			applied += applyFlexMainSizeDelta(child, childNode, -change);
		}

		const int remainder = magnitude - applied;
		if (remainder > 0 && lastShrinkChild >= 0) {
			Node &childNode = nodes[lastShrinkChild];
			applyFlexMainSizeDelta(lastShrinkChild, childNode, -remainder);
		}
	}

	// CSS `min-width: auto` / `min-height: auto` — a flex item's AUTOMATIC MINIMUM
	// SIZE: an item may not be flex-shrunk below what its own in-flow content needs.
	// The engine already honours this for text leaves (see childMainSizeIsShrinkable);
	// a container has to be measured, because a line's whole deficit lands on however
	// few items are shrinkable. On the temperature dial the face column overflows by
	// ~49px and its fan pill (`height: 8.125vmin`) was the ONLY shrinkable item, so it
	// absorbed all of it, clamped to zero, and laid out 112x0 — the pill, its dot and
	// its label recorded no commands at all. CSS overflows the container instead.
	// Applies exactly where CSS applies it: no explicit min on that axis (an explicit
	// one already floors clampSize), and overflow visible on the main axis — a
	// scroll/hidden box really does have a zero automatic minimum.
	// How many boxes a min-content measurement may visit before it gives up and
	// the caller keeps the laid-out box: a flex item can hold a whole page.
	static constexpr int kMinContentBudget = 256;

	// A box's min-content width, border box: the longest word of its text, the
	// widest of its stacked children, the sum of a row's. An explicit width or a
	// replaced box keeps its laid width. -1 once the budget runs out or a grid
	// (whose tracks this does not resolve) is met.
	int minContentBorderWidth(const Node &box, int &budget) const
	{
		if (--budget < 0) return -1;
		if (box.type == NodeType::Text) return TextRenderer::minContentWidth(box);
		const ComputedStyle &style = box.computedStyle();
		if (box.type != NodeType::View || hasExplicitWidth(box)) return box.layout.width;
		if (isDisplayGrid(style)) return -1;
		const Node *nodes = Tree::instance().nodes();
		const bool row = usesRowLayout(style);
		const int gap = row ? resolvedGap(box, false, 0, 0) : 0;
		int content = 0;
		int items = 0;
		for (int c = box.first_child; c >= 0; c = nodes[c].next_sibling) {
			const Node &child = nodes[c];
			if (isLayoutExcluded(child) || isOutOfFlowPosition(child.computedStyle().position) ||
			    suppressAnonymousWhitespace(nodes, static_cast<int>(&box - nodes), c)) continue;
			const int width = minContentBorderWidth(child, budget);
			if (width < 0) return -1;
			const int outer = width + child.computedStyle().margin[1] + child.computedStyle().margin[3];
			content = row ? content + outer + (items > 0 ? gap : 0) : std::max(content, outer);
			++items;
		}
		int width = content + boxInsets(style, true);
		if (style.min_width != kUnset) width = std::max(width, contentSizeToBorderSize(style, style.min_width, true));
		return width;
	}

	int automaticMinimumMainSize(const Node &childNode) const
	{
		const int explicitMin = isRow_ ? childNode.computedStyle().min_width : childNode.computedStyle().min_height;
		if (explicitMin != kUnset) return 0;
		if (isScrollableOverflow(isRow_ ? overflowX(childNode.computedStyle()) : overflowY(childNode.computedStyle()))) return 0;
		const Node *nodes = Tree::instance().nodes();
		int extent = 0;
		for (int c = childNode.first_child; c >= 0; c = nodes[c].next_sibling) {
			const Node &grand = nodes[c];
			// Ignored DOM whitespace has no box to contribute to the flex item's minimum.
			if (isLayoutExcluded(grand) || isOutOfFlowPosition(grand.computedStyle().position) ||
			    suppressAnonymousWhitespace(nodes, grand.parent, c)) continue;
			// layout.{x,y} are still parent-relative here: resolveAbsoluteCoords runs
			// after the whole layout pass. A text run's laid-out box is its line box,
			// as wide as the space it was offered (and offset by text-align), so it
			// would floor the item at the whole row -- `<div>BACK</div>` beside a
			// title never shrank and three `flex: 1` buttons each grew to the full
			// row. Its contribution is its fit-content width: max-content, capped at
			// that line box. Min-content alone is too small for a run that wraps --
			// "AV AV" offered 22px measures its widest line, 18px, while CSS keeps
			// the item at the 22px it shrank to from its max-content basis.
			// An element stacked in a column (or block) item is as wide as the
			// space that item was offered while it was measured -- the whole row,
			// for a zero-basis `flex: 1` body beside a bullet -- so its laid box
			// floored the item at the row and pushed it past the row's end by the
			// bullet's width. Its contribution is its min-content width (CSS
			// Flexbox 4.5), capped at that box; elements side by side in a row item
			// keep their laid ends.
			const bool stacked = !usesRowLayout(childNode.computedStyle()) && !isDisplayGrid(childNode.computedStyle());
			int end;
			if (!isRow_) {
				end = grand.layout.y + grand.layout.height + grand.computedStyle().margin[2];
			} else if (grand.type == NodeType::Text && stacked && (hasFlexBasis(childNode) || zeroBasisGrowItem(childNode))) {
				// Text stacked in an item with an authored or zeroed basis wrapped
				// against that same offered width; its widest line is no floor
				// either. Its longest word is. An auto-basis item measured its text
				// at fit-content, so it keeps the fit-content floor below ("AV AV"
				// in a 22px row stays 22px wide).
				end = boxInset(childNode.computedStyle(), 3) + std::min<int>(TextRenderer::minContentWidth(grand), grand.layout.width);
			} else if (grand.type == NodeType::Text) {
				end = boxInset(childNode.computedStyle(), 3) + std::min<int>(TextRenderer::maxContentWidth(grand), grand.layout.width);
			} else if (stacked) {
				int budget = kMinContentBudget;
				const int minContent = minContentBorderWidth(grand, budget);
				end = minContent < 0 ? grand.layout.x + grand.layout.width + grand.computedStyle().margin[1]
				                     : boxInset(childNode.computedStyle(), 3) + grand.computedStyle().margin[3] +
				                           std::min<int>(minContent, grand.layout.width) + grand.computedStyle().margin[1];
			} else {
				end = grand.layout.x + grand.layout.width + grand.computedStyle().margin[1];
			}
			if (end > extent) extent = end;
		}
		if (extent > 0) extent += isRow_ ? boxInset(childNode.computedStyle(), 1) : boxInset(childNode.computedStyle(), 2);
		// A replaced box's content size suggestion is its min-content size: the
		// natural size in the main axis, or the size a definite cross size
		// transfers through its ratio (CSS Sizing 4, 5.2.1; Flexbox 4.5).
		if (childNode.type == NodeType::Image) extent = ImageRenderer::naturalSize(childNode, isRow_) + boxInsets(childNode.computedStyle(), isRow_);
		if (preferredRatio(childNode) > 0 &&
		    ((isRow_ ? hasExplicitHeight(childNode) : hasExplicitWidth(childNode)) || definiteFlexCrossSize(node_, childNode, isRow_))) {
			const int transferred = ratioTransferredSize(childNode, isRow_ ? childNode.layout.height : childNode.layout.width, isRow_);
			extent = childNode.type == NodeType::Image ? transferred : std::max(extent, transferred);
		}
		// With a preferred aspect ratio the content size suggestion is clamped by
		// the definite minimum and maximum cross sizes converted through it
		// (CSS Flexbox 4.5).
		if (preferredRatio(childNode) > 0) {
			const int maxCross = isRow_ ? childNode.computedStyle().max_height : childNode.computedStyle().max_width;
			const int minCross = isRow_ ? childNode.computedStyle().min_height : childNode.computedStyle().min_width;
			if (maxCross != kUnset)
				extent = std::min(extent, ratioTransferredSize(childNode, contentSizeToBorderSize(childNode.computedStyle(), maxCross, !isRow_), isRow_));
			if (minCross != kUnset && minCross > 0)
				extent = std::max(extent, ratioTransferredSize(childNode, contentSizeToBorderSize(childNode.computedStyle(), minCross, !isRow_), isRow_));
		}
		if (extent <= 0) return 0;
		const int max = isRow_ ? childNode.computedStyle().max_width : childNode.computedStyle().max_height;
		if (max != kUnset) extent = std::min(extent, contentSizeToBorderSize(childNode.computedStyle(), max, isRow_));
		if (isRow_ ? hasExplicitWidth(childNode) : hasExplicitHeight(childNode)) {
			const int specified = isRow_ ? resolvedStyleWidth(childNode, mainAvail_) : resolvedStyleHeight(childNode, mainAvail_);
			extent = std::min(extent, contentSizeToBorderSize(childNode.computedStyle(), specified, isRow_));
		}
		return extent;
	}

	// CSS `min-width: auto` for a row's text item: its MIN-CONTENT width — the
	// longest unbreakable run ("stopwatch"), never the whole single line. Same
	// exemptions as automaticMinimumMainSize: an authored min-width replaces it,
	// a scroll container has none, and max-width caps it.
	int textAutomaticMinimum(const Node &text) const
	{
		const ComputedStyle &style = text.computedStyle();
		if (style.min_width != kUnset || isScrollableOverflow(overflowX(style))) return 0;
		int extent = TextRenderer::minContentWidth(text) + boxInsets(style, true);
		if (style.max_width != kUnset) extent = std::min(extent, contentSizeToBorderSize(style, style.max_width, true));
		return extent;
	}

	// A text leaf's height IS its wrapped content height (see
	// childMainSizeIsShrinkable), so a row that flexes its width must re-wrap
	// it — once, at the final width. A zero-basis item is also floored at its
	// min-content width (Flexbox 4.5), checked only when that one measurement
	// reports an unbreakable run wider than the box. Returns the final width.
	int reflowFlexedText(int child, Node &text, bool floorAtMinContent, int measuredWidth = -1)
	{
		// Wrapping at no less than the measured width (and no more than the width it
		// was measured against) breaks every line in the same place: the height
		// stands and min-content <= measured width, so no second measurement.
		if (measuredWidth >= 0 && text.layout.width >= measuredWidth && text.layout.width <= mainAvail_) return text.layout.width;
		const int previousHeight = text.layout.height;
		const int widest = TextRenderer::reflowToBoxWidth(child);
		if (floorAtMinContent && widest > text.layout.width) {
			const int floor = textAutomaticMinimum(text);
			if (floor > text.layout.width) {
				text.layout.width = clampInt16(floor);
				TextRenderer::reflowToBoxWidth(child);
			}
		}
		if (text.layout.height != previousHeight) textReflowed_ = true;
		return text.layout.width;
	}

	int applyFlexMainSizeDelta(int child, Node &childNode, int delta, int index = -1)
	{
		if (delta == 0) return 0;
		const int before = isRow_ ? childNode.layout.width : childNode.layout.height;
		int after = before + delta;
		after = clampFlexMainSize(childNode, after);
		const bool zeroBasisGrow = delta > 0 && zeroBasisGrowItem(childNode);
		const bool rowText = isRow_ && childNode.type == NodeType::Text;
		// A row's text item takes its min-content floor in reflowFlexedText, from
		// the same measurement that re-wraps it.
		if (zeroBasisGrow && !rowText) {
			const int autoMin = automaticMinimumMainSize(childNode);
			if (after < autoMin) after = autoMin;
		}
		if (delta < 0) {
			// Floor the shrink at the automatic minimum size, and never let that floor
			// GROW an item that was already smaller than its content. A row's text
			// item has no children to measure: its floor is its min-content width
			// (the whole line when it may not wrap). Floored at nothing, a nowrap
			// name in a clipped row shrank below its text and drew cut mid-letter.
			const int autoMin = rowText ? textAutomaticMinimum(childNode) : automaticMinimumMainSize(childNode);
			const int minAllowed = autoMin < before ? autoMin : before;
			if (after < minAllowed) after = minAllowed;
		}
		if (after == before) return 0;
		if (isRow_) childNode.layout.width = after;
		else childNode.layout.height = after;
		// A grown-from-zero text item may now be narrower than the width it was
		// measured (and wrapped) at.
		if (rowText && zeroBasisGrow) after = reflowFlexedText(child, childNode, true, index >= 0 && measuredWidths_ ? measuredWidths_[index] : -1);
		if (preferredRatio(childNode) > 0 && !(isRow_ ? hasExplicitHeight(childNode) : hasExplicitWidth(childNode)) &&
		    !definiteFlexCrossSize(node_, childNode, isRow_)) {
			layout_extent_t &cross = isRow_ ? childNode.layout.height : childNode.layout.width;
			cross = clampLayoutExtent(clampLayoutSize(childNode, ratioTransferredSize(childNode, after, !isRow_), !isRow_));
		} else if (isRow_ && !rowText && childNode.type != NodeType::Image && !hasExplicitHeight(childNode) &&
		           !definiteFlexCrossSize(node_, childNode, isRow_)) {
			// An auto height comes from laying the item out at its final width
			// (CSS Flexbox 9.4): content that wraps is taller in a narrower item.
			// Repositioning its children inside the height it was measured with
			// at its basis width leaves them overflowing it.
			const int previousHeight = childNode.layout.height;
			const int value = childNode.computedStyle().box_sizing == 0 ? std::max(0, after - boxInsets(childNode.computedStyle(), true)) : after;
			{
				FlexBasisScope scope(childNode, true, value);
				engine_.layoutNode(child, mainAvail_, padHeight_);
			}
			childNode.layout.width = clampLayoutExtent(after);
			if (childNode.layout.height != previousHeight) textReflowed_ = true;
			return delta > 0 ? after - before : before - after;
		}
		engine_.repositionChildren(child);
		return delta > 0 ? after - before : before - after;
	}

	int clampFlexMainSize(const Node &childNode, int size) const
	{
		return clampBorderSize(engine_, childNode, size, isRow_);
	}

	void applyJustifyContent(int remaining, int *mainOffset) const
	{
		switch (usedAlignment(node_.computedStyle().justify_content, remaining, node_.computedStyle().flex_direction_explicit && node_.computedStyle().flex_direction >= 2)) {
		case 0:
			break;
		case 1:
			*mainOffset += remaining / 2;
			break;
		case 2:
			*mainOffset += remaining;
			break;
		}
	}

	// Physical sides (0 top, 1 right, 2 bottom, 3 left) the main axis starts at
	// and the first line sits against.
	void flexStartSides(bool &reverseMain, bool &reverseCross, int &mainBefore, int &crossBefore) const
	{
#if GEA_CSS_FLEX_WRAP
        const bool wrapReversed = (node_.computedStyle().flex_wrap & 3) == 2;
#else
        constexpr bool wrapReversed = false;
#endif
		const bool flex = node_.computedStyle().display == kDisplayFlex;
		const bool logicalRow = flexRowDirection(node_.computedStyle());
		const int mode = writingMode(node_);
		const bool blockReversed = mode == 2 || mode == 3;
		const bool inlineReversed = rightToLeft(node_) != (mode == 4);
		reverseMain = flex && ((node_.computedStyle().flex_direction_explicit && node_.computedStyle().flex_direction >= 2) != (logicalRow ? inlineReversed : blockReversed));
		reverseCross = flex && ((wrapReversed) != (logicalRow ? blockReversed : inlineReversed));
		mainBefore = isRow_ ? (reverseMain ? 1 : 3) : (reverseMain ? 2 : 0);
		crossBefore = isRow_ ? (reverseCross ? 2 : 0) : (reverseCross ? 1 : 3);
	}

	// CSS Box 4 margin-trim on a flex container: the margins of items against a
	// trimmed edge of the container are zero. Along the main axis that is each
	// line's first or last item, across it every item of the first or last line.
	void trimEdgeMargins(int lineCount, TrimmedMargins &trimmed)
	{
		const int trim = rstyle(node_.computedStyle()).margin_trim;
		if (!trim || node_.computedStyle().display != kDisplayFlex || lineCount <= 0) return;
		Node *nodes = Tree::instance().nodes();
		bool reverseMain, reverseCross;
		int mainBefore, crossBefore;
		flexStartSides(reverseMain, reverseCross, mainBefore, crossBefore);
		for (int flag = 0; flag < 4; ++flag) {
			if (!(trim & (1 << flag))) continue;
			const int side = marginTrimSide(node_, flag);
			if (side == mainBefore || side == (mainBefore + 2) % 4) {
				for (int l = 0; l < lineCount; ++l)
					if (lines_[l].count) trimmed.cut(children_[side == mainBefore ? lines_[l].start : lines_[l].start + lines_[l].count - 1], side);
			} else {
				const FlexLine &line = lines_[side == crossBefore ? 0 : lineCount - 1];
				for (int i = 0; i < line.count; ++i) trimmed.cut(children_[line.start + i], side);
			}
		}
		if (trimmed.entries.empty()) return;
		for (int l = 0; l < lineCount; ++l) {
			FlexLine &line = lines_[l];
			int mainSize = std::max(0, line.count - 1) * mainGap_, crossSize = 0;
			for (int i = 0; i < line.count; ++i) {
				const Node &item = nodes[children_[line.start + i]];
				mainSize += isRow_ ? item.layout.width + item.computedStyle().margin[1] + item.computedStyle().margin[3]
				                   : item.layout.height + item.computedStyle().margin[0] + item.computedStyle().margin[2];
				crossSize = std::max(crossSize, isRow_ ? item.layout.height + item.computedStyle().margin[0] + item.computedStyle().margin[2]
				                                       : item.layout.width + item.computedStyle().margin[1] + item.computedStyle().margin[3]);
			}
			line.mainSize = mainSize;
			line.crossSize = std::max(line.strutSize, baselineCrossSize(line.start, line.count, crossSize));
		}
	}

	void positionLineChildren(const FlexLine &line, Node *nodes, int mainOffset, int crossOffset, int autoSpace = 0, int autoCount = 0, int distributedFree = 0)
	{
		bool reverseMain, reverseCross;
		int mainBefore, crossBefore;
		flexStartSides(reverseMain, reverseCross, mainBefore, crossBefore);
		const int mainAfter = (mainBefore + 2) % 4;
		const int crossAfter = (crossBefore + 2) % 4;
		int autoUsed = 0;
		auto autoMargin = [&](const Node &child, int side) {
			if (!(child.computedStyle().margin_auto & (1 << side)) || !autoCount) return 0;
			const int before = autoSpace * autoUsed / autoCount;
			return autoSpace * ++autoUsed / autoCount - before;
		};
		// First baselines of this line's baseline-aligned children (rows only):
		// every such child's baseline lands on the line's max baseline, matching
		// CSS `align-items: baseline` (a 12px range label shares the 14px
		// condition's baseline instead of top-aligning).
		int lineMaxBaseline = 0;
		int lineMaxLastDescent = 0, lineMaxLastAscent = 0;
		if (isRow_) {
			for (int i = 0; i < line.count; i++) {
				Node &probe = nodes[children_[line.start + i]];
				if ((probe.computedStyle().margin_auto & 5) || usesBaselineFallback(probe)) continue;
				if (crossAlignFor(probe) == kAlignLastBaseline) {
					const int baseline = childBaseline(probe, true);
					lineMaxLastDescent = std::max(lineMaxLastDescent, probe.computedStyle().margin[2] + probe.layout.height - baseline);
					lineMaxLastAscent = std::max(lineMaxLastAscent, probe.computedStyle().margin[0] + baseline);
				}
				if (crossAlignFor(probe) != 5) continue;
				const int baseline = probe.computedStyle().margin[0] + childBaseline(probe);
				if (baseline > lineMaxBaseline) lineMaxBaseline = baseline;
			}
		}

		for (int i = 0; i < line.count; i++) {
			const int child = children_[line.start + i];
			Node &childNode = nodes[child];

			const int mainMarginBefore = childNode.computedStyle().margin[mainBefore] + autoMargin(childNode, mainBefore);
			const int mainMarginAfter = childNode.computedStyle().margin[mainAfter] + autoMargin(childNode, mainAfter);
			const int crossMarginBefore = childNode.computedStyle().margin[crossBefore];
			const int crossMarginAfter = childNode.computedStyle().margin[crossAfter];
			const int crossSize = isRow_ ? childNode.layout.height : childNode.layout.width;
			const int crossTotal = crossSize + crossMarginBefore + crossMarginAfter;

			mainOffset += mainMarginBefore;
			int crossPosition = crossOffset + crossMarginBefore;
			const bool crossAutoBefore = childNode.computedStyle().margin_auto & (1 << crossBefore);
			const bool crossAutoAfter = childNode.computedStyle().margin_auto & (1 << crossAfter);
			if (crossAutoBefore || crossAutoAfter) {
				const int free = std::max(0, line.crossSize - crossTotal);
				if (crossAutoBefore) crossPosition += crossAutoAfter ? free / 2 : free;
			} else {
				positionCrossAxisChild(child, childNode, line.crossSize, crossMarginBefore, crossMarginAfter, crossTotal, &crossPosition, lineMaxBaseline, std::max(lineMaxLastAscent, line.crossSize - lineMaxLastDescent));
				// Baselines are distances from physical top. Reversing the line
				// order must not mirror each item's baseline inside that line.
				const int alignment = crossAlignFor(childNode) & 15;
				if (isRow_ && reverseCross && (alignment == 5 || alignment == kAlignLastBaseline) && !usesBaselineFallback(childNode))
					crossPosition = crossOffset + line.crossSize - (crossPosition - crossOffset) - crossSize;
			}

			if (isRow_) {
				childNode.layout.x = mainOffset + distributedAlignmentOffset(node_.computedStyle().justify_content, distributedFree, i, line.count);
				childNode.layout.y = crossPosition;
			} else {
				childNode.layout.x = crossPosition;
				childNode.layout.y = mainOffset + distributedAlignmentOffset(node_.computedStyle().justify_content, distributedFree, i, line.count);
			}

			const bool reverseX = isRow_ ? reverseMain : reverseCross;
			const bool reverseY = isRow_ ? reverseCross : reverseMain;
			if (reverseX) childNode.layout.x = node_.layout.width - childNode.layout.x - childNode.layout.width + boxInset(node_.computedStyle(), 3) - boxInset(node_.computedStyle(), 1);
			if (reverseY) childNode.layout.y = node_.layout.height - childNode.layout.y - childNode.layout.height + boxInset(node_.computedStyle(), 0) - boxInset(node_.computedStyle(), 2);

			const int mainSize = isRow_ ? childNode.layout.width : childNode.layout.height;
			mainOffset += mainSize + mainMarginAfter + mainGap_;
			// Flex items own their boxes; nothing here shares a line box. Ink
			// centring stays for a text item the container centres vertically,
			// which is where optical centring is what the author asked for. Any
			// other text item sits on its baseline, as the anonymous block around
			// bare flex text puts it (CSS Flexbox 4).
			const int verticalAlignment = isRow_ ? crossAlignFor(childNode) : node_.computedStyle().justify_content;
			const bool centredText = verticalAlignment >= 0 && (verticalAlignment & 15) == 1;
			const bool baselineText = childNode.type == NodeType::Text && node_.computedStyle().display == kDisplayFlex && !centredText;
			childNode.render.inline_baseline = baselineText ? 1 : 0;
			childNode.render.inline_fragmented = 0;
		}
	}

	// Cross-axis alignment in force for one item. `align-self` always wins.
	// Otherwise an INLINE formatting row aligns on the shared baseline — that is
	// what an inline formatting context does, and `align-items` has no effect on
	// a block container, so the parent's value is not consulted there. A real
	// flex container keeps reading `align-items`.
	int crossAlignFor(const Node &childNode) const
	{
		if (childNode.computedStyle().align_self >= 0) return childNode.computedStyle().align_self;
		return inlineRow_ ? 5 : node_.computedStyle().align_items;
	}

	// Baseline alignment needs baselines that cross the cross axis. When a flex
	// item's inline axis runs along the cross axis instead (a column, or a row
	// of a vertical container), it uses the fallback: self-start/self-end in its
	// own writing mode, which wrap-reverse does not flip.
	bool usesBaselineFallback(const Node &childNode) const
	{
		const int keyword = crossAlignFor(childNode) & 15;
		return node_.computedStyle().display == kDisplayFlex && !inlineRow_ && (keyword == 5 || keyword == kAlignLastBaseline) &&
		       (writingMode(childNode) == 0) == !isRow_;
	}

	void positionCrossAxisChild(int child, Node &childNode, int lineCrossSize, int crossMarginBefore, int crossMarginAfter, int crossTotal, int *crossPosition, int lineMaxBaseline, int lineLastBaseline)
	{
#if GEA_CSS_FLEX_WRAP
        const bool wrapReversed = (node_.computedStyle().flex_wrap & 3) == 2;
#else
        constexpr bool wrapReversed = false;
#endif
		const int alignment = crossAlignFor(childNode);
		auto resolveAlign = [&] {
			int used = physicalSelfAlignment(node_, childNode, alignment, lineCrossSize - crossTotal, !isRow_);
			if (used < 0 && usesBaselineFallback(childNode))
				used = baselineFallbackAlignment(node_, childNode, alignment, lineCrossSize - crossTotal, !isRow_, false);
			if (used >= 0) {
				const bool reversed = gridAxisReversed(node_, !isRow_) != (wrapReversed);
				if (reversed) used = used == 2 ? 6 : 2;
			} else used = usedAlignment(alignment, lineCrossSize - crossTotal, wrapReversed);
			return used;
		};
		int align = resolveAlign();
		// A column item that is not stretched is fit-content in the cross axis
		// (CSS Flexbox 9.4 step 11, csswg-drafts#11784): once a line of a
		// multi-line container grows wider than the container, the item fits
		// into the line instead, keeping its main size.
		if (align != 0 && !isRow_ && lineCrossSize > padWidth_ && childNode.type == NodeType::View &&
		    !hasExplicitWidth(childNode) && childNode.computedStyle().width_percent == kUnset &&
		    childNode.computedStyle().width_expression == -1 && writingMode(childNode) == 0) {
			const int room = lineCrossSize - crossMarginBefore - crossMarginAfter;
			if (room > childNode.layout.width) {
				const int x = childNode.layout.x, y = childNode.layout.y, width = childNode.layout.width, height = childNode.layout.height;
				int sizes[2] = {0, 0};
				{
					IntrinsicSizeScope scope(childNode, 1, true);
					for (int mode = 1; mode <= 2; ++mode) {
						scope.constraint = mode;
						engine_.layoutNode(child, mode == 1 ? 1 : 32767, height, true);
						sizes[mode - 1] = childNode.layout.width;
					}
				}
				const int fitted = std::max(width, std::min(sizes[1], std::max(sizes[0], room)));
				childNode.layout.x = x;
				childNode.layout.y = y;
				childNode.layout.width = fitted;
				childNode.layout.height = height;
				engine_.repositionChildren(child);
				childNode.layout.width = fitted;
				childNode.layout.height = height;
				crossTotal += fitted - width;
				align = resolveAlign();
			}
		}
		switch (align) {
			case 0:
			// Stretching re-lays the item's subtree only when its box actually
			// changes: its children are already laid out for the box it has.
			// Re-laying every stretched item regardless doubled the work at each
			// nesting level (each ancestor's reposition re-stretched the whole
			// subtree below it) -- a list of rows six flex boxes deep laid each
			// text out ~300 times per pass.
			if (isRow_) {
				if (!hasExplicitHeight(childNode) && !isIntrinsicSizeExpression(childNode.computedStyle().height_expression)) {
					const int stretched = lineCrossSize - crossMarginBefore - crossMarginAfter;
					if (childNode.layout.height != stretched) {
						childNode.layout.height = stretched;
						engine_.repositionChildren(child);
					}
				}
			} else if (!hasExplicitWidth(childNode) && !isIntrinsicSizeExpression(childNode.computedStyle().width_expression) &&
			           (node_.computedStyle().display == kDisplayFlex ||
			            (childNode.type != NodeType::Image && tableRole(childNode.computedStyle()) != kTableRoleTable))) {
				// Block flow does not stretch a replaced image (CSS 2.2 10.3.4) or
				// a table, whose automatic width is its own (17.5.2).
				const int stretched = lineCrossSize - crossMarginBefore - crossMarginAfter;
				if (childNode.layout.width != stretched) {
					childNode.layout.width = stretched;
					engine_.repositionChildren(child);
				}
			}
			break;
		case 1:
			*crossPosition += (lineCrossSize - crossTotal) / 2;
			break;
		case 2:
			*crossPosition += lineCrossSize - crossTotal;
			break;
		case kAlignLastBaseline:
			if (isRow_) {
				*crossPosition += lineLastBaseline - childBaseline(childNode, true) - crossMarginBefore;
			} else if (lineCrossSize >= crossTotal) {
				*crossPosition += lineCrossSize - crossTotal;
			}
			break;
		case 5:
			// align-items/align-self: baseline (rows). Columns fall back to start,
			// matching CSS, where baseline alignment only applies across an inline axis.
			if (isRow_) {
				const int shift = lineMaxBaseline - (crossMarginBefore + childBaseline(childNode));
				if (shift > 0) *crossPosition += shift;
			}
			break;
		}
	}

	// First/last baseline of a flex child, measured from its border-box top. Text
	// leaves use the resolved atlas font's ascender — the glyph rasterizer
	// places runs at `top + ascender - bearingY`, so this matches the drawn
	// pixels exactly. Flex items synthesize missing baselines from border edges;
	// inline boxes use margin edges.
	// CSS aligns a non-replaced inline box by its line-height box, which can
	// differ from its layout box when the line-height is below the font size.
	bool alignsByLineHeight(const Node &item) const
	{
		return item.type == NodeType::Text ||
		       (item.type == NodeType::View && item.first_child >= 0 && LayoutEngine::isCssInlineLevelBox(item) &&
		        LayoutEngine::isInlineLevelNode(item));
	}

	// The aligned box of an item, as its reach above and below the item's
	// own baseline.
	void alignedBox(const Node &item, int &above, int &below) const
	{
		if (alignsByLineHeight(item)) {
			const auto own = TextRenderer::inlineFontMetrics(item.computedStyle());
			above = own.strutAscent;
			below = own.strutDescent;
			return;
		}
		above = item.computedStyle().margin[0] + childBaseline(item);
		below = item.layout.height + item.computedStyle().margin[2] - childBaseline(item);
	}

	// vertical-align of a one-line inline item: how far below its baseline
	// position it sits. top and bottom align to the line box instead.
	int verticalAlignShift(const Node &item) const
	{
		const int align = item.computedStyle().vertical_align;
		if (align < 3) return 0;
		const auto parent = TextRenderer::inlineFontMetrics(node_.computedStyle());
		int above = 0, below = 0;
		alignedBox(item, above, below);
		if (align == 3) return (above - below) / 2 - parent.xHeight / 2;
		if (align == 4) return above - parent.ascent;
		if (align == 5) return parent.descent - below;
		return align == 6 ? parent.fontSize / 5 : -(parent.fontSize / 3);
	}

	// How far an item reaches above and below the line's baseline. A shifted
	// item contributes its aligned box; baseline items keep their layout box.
	void lineExtent(const Node &item, int &ascent, int &descent) const
	{
		const int shift = verticalAlignShift(item);
		if (contentlessInlineBox(item)) ascent = descent = 0;
		else if (item.computedStyle().vertical_align >= 3) alignedBox(item, ascent, descent);
		else {
			ascent = item.computedStyle().margin[0] + childBaseline(item);
			descent = item.layout.height + item.computedStyle().margin[2] - childBaseline(item);
		}
		// A non-replaced inline box's vertical padding, border and margin do
		// not enter the line box height (CSS 2.2 10.8.1): its layout box holds
		// a line of its own between them, and that line is what the parent's
		// line box contains.
		if (item.type == NodeType::View && item.first_child >= 0 && !isAtomicInline(item.computedStyle()) &&
		    LayoutEngine::isCssInlineLevelBox(item) && LayoutEngine::isInlineLevelNode(item)) {
			ascent -= item.computedStyle().margin[0] + boxInset(item.computedStyle(), 0);
			descent -= item.computedStyle().margin[2] + boxInset(item.computedStyle(), 2);
		}
		ascent -= shift;
		descent += shift;
	}

	// The baseline of a block container's last in-flow line box, or -1 without
	// one. A block child without line boxes adds none; one that clips its
	// overflow stands for its bottom margin edge.
	int lastLineBaseline(const Node &block) const
	{
		const Node *nodes = Tree::instance().nodes();
		for (int c = block.last_child; c >= 0; c = nodes[c].prev_sibling) {
			const Node &inner = nodes[c];
			if (isDisplayNone(inner.computedStyle()) || isOutOfFlowPosition(inner.computedStyle().position) || inner.computedStyle().float_side ||
			    collapsibleSpaceOnly(inner)) continue;
			// Blocks and inline boxes are searched in turn; atomic boxes and text
			// sit on a line of this container.
			if (inner.type == NodeType::View && inner.computedStyle().display == kDisplayBlock && !isAtomicInline(inner.computedStyle())) {
				if (blockLevelView(inner) && overflowEstablishesContext(inner.computedStyle()))
					return inner.layout.y + inner.layout.height + inner.computedStyle().margin[2];
				const int line = lastLineBaseline(inner);
				if (line >= 0) return inner.layout.y + line;
				continue;
			}
			return inner.layout.y + childBaseline(inner, true);
		}
		return -1;
	}

	int childBaseline(const Node &childNode, bool last = false) const
	{
		if ((childNode.type == NodeType::Text || isLineBreak(childNode)) && childNode.computedStyle().font_id >= 0)
			return TextRenderer::baselineOffset(childNode, last);
		// An inline-block takes its last line box's baseline, or its bottom
		// margin edge when it has none or clips its overflow (CSS 2.2 10.8.1).
		// Lines across this one give none along it either (CSS Inline 3, 4.1.2).
		if (childNode.type == NodeType::View && childNode.computedStyle().display == kDisplayBlock && isAtomicInline(childNode.computedStyle())) {
			const bool orthogonal = (writingMode(childNode) != 0) != (writingMode(node_) != 0);
			const int line = overflowEstablishesContext(childNode.computedStyle()) || orthogonal ? -1 : lastLineBaseline(childNode);
			return line >= 0 ? line : childNode.layout.height + childNode.computedStyle().margin[2];
		}
		// An inline wrapper (a <span> around text) carries no text of its own, so
		// CSS takes the baseline of its FIRST in-flow line box. Its children were
		// already positioned by measureChildren, and layout.y is still parent-
		// relative at this point, so the child's own offset inside the wrapper is
		// exactly its baseline's distance from the wrapper's top. Without this a
		// span-wrapped run reported its bottom margin edge as its baseline and
		// dropped below every bare text run beside it.
		if (childNode.type == NodeType::View && childNode.first_child >= 0) {
			const Node *nodes = Tree::instance().nodes();
			for (int c = last ? childNode.last_child : childNode.first_child; c >= 0; c = last ? nodes[c].prev_sibling : nodes[c].next_sibling) {
				const Node &inner = nodes[c];
				// Collapsible white space alone makes no line box, so no baseline.
				if (isLayoutExcluded(inner) || isOutOfFlowPosition(inner.computedStyle().position) || collapsibleSpaceOnly(inner)) continue;
				return inner.layout.y + childBaseline(inner, last);
			}
		}
		if (inlineRow_ && contentlessInlineBox(childNode)) return TextRenderer::inlineFontMetrics(childNode.computedStyle()).ascent;
		// Bitmap-font text has no glyph metrics: its baseline is the bottom of a
		// line box, its first one when it wraps, so the items beside that line do
		// not drop to its last.
		if (childNode.type == NodeType::Text && !last) {
			const ComputedStyle &style = childNode.computedStyle();
			const int firstLineBottom = boxInset(style, 0) + usedLineHeight(style.line_height, style.font_size > 0 ? style.font_size : 16);
			if (childNode.layout.height > firstLineBottom) return firstLineBottom;
		}
		return childNode.layout.height + (inlineRow_ ? childNode.computedStyle().margin[2] : 0);
	}

	int totalCrossSize(int lineCount) const
	{
		int total = 0;
		for (int i = 0; i < lineCount; i++) total += lines_[i].crossSize + (i > 0 ? crossGap_ : 0);
		return total;
	}

	int maxMainSize(int lineCount) const
	{
		int max = 0;
		for (int i = 0; i < lineCount; i++) {
			if (lines_[i].mainSize > max) max = lines_[i].mainSize;
		}
		return max;
	}

	LayoutEngine &engine_;
	Node &node_;
	int *children_ = nullptr;
	int childCount_ = 0;
	bool isRow_ = false;
	// True when this row is a synthesized INLINE FORMATTING context (a block
	// whose in-flow children are all inline-level), not a declared flex row.
	bool inlineRow_ = false;
	bool assignedSize_ = false;
	int mainAvail_ = 0;
	int padWidth_ = 0;
	int padHeight_ = 0;
	FlexLine *lines_ = nullptr;
	std::vector<FlexLine> extraLines_;
	// Sole runs placeLineItems widened to the offered line: the run, its own
	// width, and its widened width less the line's.
	struct WidenedRun { int id, natural, extra; };
	std::vector<WidenedRun> widenedRuns_;
	int flowLineCount_ = 0;  // line boxes the last layoutInlineFlowAt formed
	bool firstLineStylesRejected_ = false;
	int mainGap_ = 0;
	int crossGap_ = 0;
	static constexpr int kUnresolvedBasis = INT_MIN;
	mutable int percentageBasis_ = kUnresolvedBasis;
	// LayoutScratch slice parallel to children_; see applyFlexBasis.
	int16_t *measuredWidths_ = nullptr;
	// Set when flexing a row's text item re-wrapped it to a different height,
	// so the line's cross size has to be re-derived (see positionLines).
	bool textReflowed_ = false;
};

// CSS inline-level classification. Browsers flow inline-level boxes (text,
// replaced <img>, and inline elements like <span>/<a>/<em>) horizontally on a
// line inside a block; gea has no separate inline formatting context, so a plain
// block whose in-flow children are ALL inline-level is laid out as a flex row
// (see LayoutNodePass::resolveRowDirection) to match that. A child the app gave
// display:flex/grid is its own formatting context, not inline.
static bool isInlineLevelTag(const char *tag)
{
	return std::strcmp(tag, "br") == 0 || std::strcmp(tag, "span") == 0 || std::strcmp(tag, "a") == 0 || std::strcmp(tag, "b") == 0 ||
	       std::strcmp(tag, "i") == 0 || std::strcmp(tag, "em") == 0 || std::strcmp(tag, "strong") == 0 ||
	       std::strcmp(tag, "small") == 0 || std::strcmp(tag, "label") == 0 || std::strcmp(tag, "code") == 0 ||
	       std::strcmp(tag, "u") == 0 || std::strcmp(tag, "sub") == 0 || std::strcmp(tag, "sup") == 0 ||
	       std::strcmp(tag, "mark") == 0;
}

// Tag ids are interned once and never reused, so the answer per id is fixed:
// layout asks for every node on every pass, where the string test is up to 14
// strcmps. Layout runs on one core, so the cache needs no lock.
static bool isInlineLevelTagId(int16_t id)
{
	static std::vector<std::int8_t> cache;
	if (id < 0) return isInlineLevelTag(tagFromId(id));
	const auto index = static_cast<std::size_t>(id);
	if (index >= cache.size()) cache.resize(index + 16, -1);
	if (cache[index] < 0) cache[index] = isInlineLevelTag(tagFromId(id)) ? 1 : 0;
	return cache[index] != 0;
}

// A view that is an inline box: an authored display: inline, or an inline-level
// tag with no authored display.
static bool inlineBoxView(const Node &n)
{
	return n.type == NodeType::View && (n.computedStyle().display_explicit ? isInlineBoxDisplay(n.computedStyle()) : isInlineLevelTagId(n.tag_id));
}

// A block container with a column count or width (CSS Multi-column 2).
// Spanning elements (column-span: all) split the columns into sets, which
// this layout does not do: such a container keeps a single column.
bool isMulticolContainer(const Node &node)
{
	const RareStyle &rs = rstyle(node.computedStyle());
	if ((rs.column_count <= 0 && rs.column_width <= 0) || node.type != NodeType::View || node.computedStyle().display != kDisplayBlock ||
	    tableRole(node.computedStyle()) == kTableRoleTable || (LayoutEngine::isCssInlineLevelBox(node) && LayoutEngine::isInlineLevelNode(node))) return false;
	// With continue: discard (bit 32) only the first column set is shown, so a
	// spanner can only follow it: the content from the first spanner on is
	// discarded with the overflow columns (layoutColumns).
	if (rs.line_clamp_flags & 32) return true;
	const Node *nodes = Tree::instance().nodes();
	for (int c = node.first_child; c >= 0; c = nodes[c].next_sibling)
		if (rstyle(nodes[c].computedStyle()).line_clamp_flags & 64) return false;
	return true;
}

#if GEA_CSS_MULTICOL
// column-gap: normal is 1em in a multicol container.
int multicolGap(const Node &node, int available)
{
	const auto &s = node.computedStyle();
	if (s.column_gap_percent != kUnset) return std::max(0, resolvePercentSize(available, s.column_gap_percent));
	if (s.column_gap != kUnset) return std::max(0, static_cast<int>(s.column_gap));
	return s.gap > 0 ? s.gap : s.font_size;
}
#endif

// An inline box with nothing to show: no insets and no visible box.
bool emptyInlineBox(const Node &node)
{
	return !boxInsets(node.computedStyle(), true) && !boxInsets(node.computedStyle(), false) && FlexLayoutPass::paintsNoBox(node);
}

// An inline box with nothing in flow, nothing of its own to paint and no
// authored size. On a line it still has its font's content area (CSS 2.2
// 10.6.1), where its out-of-flow children find their containing block, but as
// before it adds no height to the line.
bool contentlessInlineBox(const Node &node)
{
	// Line layout asks for every item: text and boxes with width leave first.
	if (node.type != NodeType::View || node.layout.width != 0) return false;
	const Node *nodes = Tree::instance().nodes();
	const int id = static_cast<int>(&node - nodes);
	for (int c = node.first_child; c >= 0; c = nodes[c].next_sibling)
		if (!isDisplayNone(nodes[c].computedStyle()) && !isOutOfFlowPosition(nodes[c].computedStyle().position) && !suppressAnonymousWhitespace(nodes, id, c)) return false;
	return inlineBoxView(node) && !isLineBreak(node) && !isAtomicInline(node.computedStyle()) && !hasExplicitWidth(node) && !hasExplicitHeight(node) && emptyInlineBox(node);
}

// A view that is block-level in its parent: neither an inline box nor an
// atomic inline-level box (inline-block, inline-flex).
bool blockLevelView(const Node &node)
{
	return node.type == NodeType::View && !isAtomicInline(node.computedStyle()) && !inlineBoxView(node);
}

// Box-tree projection for inline ancestors split by in-flow blocks. The DOM
// ancestry still owns inheritance, events, relative translation, and painting.
// Visible inline decorations require fragments; keep those on their own path.
bool splitInlineWrapper(const Node *nodes, int id)
{
	const Node &n = nodes[id];
	if (!inlineBoxView(n) || n.computedStyle().float_side || isOutOfFlowPosition(n.computedStyle().position) ||
	    !FlexLayoutPass::paintsNoBox(n) || boxInsets(n.computedStyle(), true) || boxInsets(n.computedStyle(), false) ||
	    n.computedStyle().margin[1] || n.computedStyle().margin[3] || n.computedStyle().opacity != 255 || overflowEstablishesContext(n.computedStyle())) return false;
	bool containsBlock = false, outOfFlow = false, inFlow = false;
	for (int c = n.first_child; c >= 0; c = nodes[c].next_sibling) {
		const Node &child = nodes[c];
		if (isLayoutExcluded(child)) continue;
		// Out-of-flow children stay with the wrapper, whose fragments contain them
		// (LayoutNodePass::positionFragmentedInlineChildren).
		if (isOutOfFlowPosition(child.computedStyle().position)) { outOfFlow = true; continue; }
		inFlow |= child.type != NodeType::Text || child.text.find_first_not_of(" \t\r\n\f") != std::string::npos;
		// A float inside an inline belongs to the enclosing block's float context.
		if (child.computedStyle().float_side) { containsBlock = true; continue; }
		// A forced break splits the inline across line boxes.
		if (isLineBreak(child)) { containsBlock = true; continue; }
		if (blockLevelView(child)) containsBlock = true;
		if (splitInlineWrapper(nodes, c)) containsBlock = true;
	}
	// Out-of-flow children beside content take their static positions on the
	// lines that content wraps across, which a box of its own would not share.
	return containsBlock || (outOfFlow && inFlow);
}

// An inline box with visible decorations split by an in-flow block (CSS 2.2
// 9.2.1.1) keeps its box but lays its inline runs out as fragments: shrink-
// wrapped like the unsplit span, open on the split sides. The blocks sit on
// the parent's content edges. Only a span on its own line (Gea reads vertical
// margins so) starts at those edges.
bool splitDecoratedInline(const Node *nodes, int id)
{
	const Node &n = nodes[id];
	if (!LayoutEngine::isCssInlineLevelBox(n) || LayoutEngine::isInlineLevelNode(n) || n.type != NodeType::View ||
	    n.computedStyle().display != kDisplayBlock || emptyInlineBox(n) || overflowEstablishesContext(n.computedStyle())) return false;
	for (int c = n.first_child; c >= 0; c = nodes[c].next_sibling) {
		const Node &child = nodes[c];
		if (!isDisplayNone(child.computedStyle()) && !isOutOfFlowPosition(child.computedStyle().position) && !child.computedStyle().float_side &&
		    blockLevelView(child)) return true;
	}
	return false;
}

int formattingEdgeNode(const Node *nodes, int id, bool last)
{
	if (!splitInlineWrapper(nodes, id)) return id;
	for (int c = last ? nodes[id].last_child : nodes[id].first_child; c >= 0; c = last ? nodes[c].prev_sibling : nodes[c].next_sibling) {
		const Node &child = nodes[c];
		if (isLayoutExcluded(child) || isOutOfFlowPosition(child.computedStyle().position) || child.computedStyle().float_side) continue;
		if (isAnonymousTextNode(child) && (child.computedStyle().white_space == 0 || child.computedStyle().white_space == 1) &&
		    child.text.find_first_not_of(" \t\r\n\f") == std::string::npos) continue;
		return formattingEdgeNode(nodes, c, last);
	}
	return -1;
}

template<class Visit>
void visitFormattingChildren(const Node *nodes, int parent, const Visit &visit, bool reverse = false)
{
	const bool project = nodes[parent].computedStyle().display == kDisplayBlock && !nodes[parent].computedStyle().flex_direction_explicit;
	for (int c = reverse ? nodes[parent].last_child : nodes[parent].first_child; c >= 0; c = reverse ? nodes[c].prev_sibling : nodes[c].next_sibling) {
		if (project && splitInlineWrapper(nodes, c)) visitFormattingChildren(nodes, c, visit, reverse);
		else visit(c);
	}
}

#if GEA_CSS_WRITING_MODE
// CSS Writing Modes 3, 7: a vertical-lr or vertical-rl block container that
// formats inline content or columns lays its subtree out in the logical
// frame, where the inline axis runs across and the block axis down, with the
// horizontal algorithms; finish() then turns every box below it physical. Its
// own box stays physical: its parent sizes and places it. While it runs, the
// subtree's styles are rotated into that frame and gVerticalFlowRoot names it.
class VerticalFlow {
public:
	// 1 (vertical-lr) or 2 (vertical-rl) when node `id` starts a vertical
	// flow, else 0. Only one runs at a time, and its subtree must keep one
	// writing mode and hold no replaced content.
	static int modeFor(const Node *nodes, int id);
	VerticalFlow(int root, int mode);
	void finish();

private:
	struct SavedStyle { int id; ComputedStyle style; int16_t rotatedRare; };
	void enter(Node *nodes, int id);
	int root_, mode_;
	// Shared by every flow, as flows never nest: cleared, never freed.
	static inline std::vector<SavedStyle> saved_;
	static inline std::vector<int> placed_;
};
#endif

#if GEA_CSS_TABLES && GEA_CSS_SIDE_BORDERS && GEA_CSS_BORDER_RELIEF
// One side of a border, as cascaded or as border-collapse resolved it.
struct CollapsedBorderSide {
	int width = 0;
	style_color_t color = 0;
	uint8_t alpha = 255;
	uint8_t relief = 0;
	// border-style none or hidden: the side has no border (borderSideHasStyle).
	bool none = false;
	bool operator==(const CollapsedBorderSide &o) const { return width == o.width && color == o.color && alpha == o.alpha && relief == o.relief && none == o.none; }
};
// A table part's cascaded borders, and what the collapsing model wrote over
// them. When its style no longer holds what was written, the cascade ran
// again and its values are the cascaded ones.
struct CollapsedBorderState {
	CollapsedBorderSide cascaded[4], written[4];
};
std::unordered_map<int, CollapsedBorderState> gCollapsedBorders;

CollapsedBorderSide readBorderSide(const ComputedStyle &style, int side)
{
	CollapsedBorderSide b;
	b.width = computedBorderWidth(style, side);
	b.color = borderPaintColor(style, side);
	b.alpha = borderPaintAlpha(style, side);
	b.relief = rstyle(style).border_relief[side];
	b.none = !borderSideHasStyle(style, side);
	return b;
}

void writeBorderSide(ComputedStyle &style, int side, const CollapsedBorderSide &b)
{
	rstyleMut(style).border_relief[side] = b.relief;
	setBorderSideStyle(style, side, !b.none);
	setComputedBorderWidth(style, side, b.width, nullptr);
	rstyleMut(style).border_side_color[side] = b.color;
	rstyleMut(style).border_side_alpha[side] = b.alpha;
	// An explicit, non-currentColor side color; folds away without border colors.
	setBorderColorBinding(style, side, false);
}

// The cascaded borders of table part `id`.
const CollapsedBorderState &cascadedBorders(Node *nodes, int id)
{
	auto found = gCollapsedBorders.find(id);
	const ComputedStyle &style = nodes[id].computedStyle();
	bool current = found != gCollapsedBorders.end();
	for (int side = 0; side < 4 && current; ++side) current = readBorderSide(style, side) == found->second.written[side];
	if (!current) {
		CollapsedBorderState state;
		for (int side = 0; side < 4; ++side) state.cascaded[side] = state.written[side] = readBorderSide(style, side);
		found = gCollapsedBorders.insert_or_assign(id, state).first;
	}
	return found->second;
}

void writeCollapsedBorders(Node *nodes, int id, const CollapsedBorderSide sides[4])
{
	cascadedBorders(nodes, id);
	auto &state = gCollapsedBorders[id];
	bool same = true;
	for (int side = 0; side < 4; ++side) same &= readBorderSide(nodes[id].computedStyle(), side) == sides[side];
	if (!same) {
		ComputedStyle &style = nodes[id].mutableStyle();
		for (int side = 0; side < 4; ++side) writeBorderSide(style, side, sides[side]);
	}
	for (int side = 0; side < 4; ++side) state.written[side] = readBorderSide(nodes[id].computedStyle(), side);
}
#endif

class LayoutNodePass {
public:
	LayoutNodePass(LayoutEngine &engine, int id, int availWidth, int availHeight)
		: engine_(engine), id_(id), availWidth_(availWidth), availHeight_(availHeight), nodes_(Tree::instance().nodes()), node_(nodes_[id])
	{
	}

	// The parent assigns this box's width after the pass (gAssignedWidth).
	void markAssignedWidth() { assignedWidth_ = true; }

	void run()
	{
		invalidateInlineChildMetadata();
#if GEA_CSS_FIRST_LINE
		if (NodeRareData *rare = rareDataFor(id_)) rare->firstLineBackground.lineValid = false;
#endif
		if (isLayoutExcluded(node_)) return;
#if GEA_CSS_WRITING_MODE
		const int verticalFlow = treeState().verticalWritingSeen ? verticalFlowMode() : 0;
#endif
		prepareOwnSize();

		if (isLineBreak(node_) && LayoutEngine::isInlineLevelNode(node_) &&
		    (node_.parent < 0 || (nodes_[node_.parent].computedStyle().display != kDisplayFlex && !isDisplayGrid(nodes_[node_.parent].computedStyle())))) {
			node_.layout.width = 0;
			node_.layout.height = clampLayoutExtent(TextRenderer::measureHeight(" ", node_.computedStyle().font_id,
			    node_.computedStyle().font_size, 0, node_.computedStyle().line_height));
			return;
		}

		if (node_.type == NodeType::Text) {
			const std::int64_t __tmT0 = refreshPerfNowUs();
			TextRenderer::layout(id_, availWidth_);
			GEA_REFRESH_PERF(refreshPerfStatsMutable().treeLayoutTextUs += refreshPerfNowUs() - __tmT0);
			return;
		}

		if (node_.type == NodeType::Image && node_.image_id >= 0) {
			// An axis the pass resolved (a length, a flex basis, the final size
			// of an intrinsic keyword) stands; the others take the natural size.
			ImageRenderer::layout(id_, !hasExplicitWidth(node_), !hasExplicitHeight(node_));
			return;
		}

		if (node_.type == NodeType::View && std::strcmp(tagFromId(node_.tag_id), "input") == 0) {
			InputRenderer::layout(id_, availWidth_);
			return;
		}

		if (NodeRareData *rare = rareDataFor(id_)) {
#if GEA_CSS_MULTICOL
			rare->multicol.valid = false;
#endif
			rare->inlineParts.clear();
		}
#if GEA_CSS_WRITING_MODE
		if (verticalFlow) {
			VerticalFlow flow(id_, verticalFlow);
			layoutOwnContent();
			flow.finish();
			return;
		}
#endif
		layoutOwnContent();
	}

	void layoutOwnContent()
	{
#if GEA_CSS_TABLES
		if (tableRole(node_.computedStyle()) == kTableRoleTable) {
			layoutTable(false);
			return;
		}
#endif
#if GEA_CSS_MULTICOL
		const ColumnGeometry columns = columnGeometry();
		if (columns.count > 0) layoutColumns(columns);
		else layoutContent();
#else
		layoutContent();
#endif
	}

#if GEA_CSS_WRITING_MODE
	// Clears this box's vertical-flow mark, which VerticalFlow::finish sets
	// again on the boxes it transposes, and says whether it starts one.
	int verticalFlowMode()
	{
		node_.render.vertical_flow = 0;
		return VerticalFlow::modeFor(nodes_, id_);
	}
#endif

	void layoutContent()
	{
		const int padWidth = paddedWidth();
		const int padHeight = paddedHeight();
		const bool inlineRow = resolveInlineFormattingRow();
		const bool isRow = inlineRow || resolveRowDirection();
		const int mainAvail = isRow ? padWidth : padHeight;

		ScratchFrame scratch;
		if (!scratch.valid()) return;

		const int childCount = collectFormattingChildren(scratch.children(), kMaxChildren);
		if (childCount == 0 && !isDisplayGrid(node_.computedStyle())) {
			// Inline button captions are stored on the control, without a Text child.
			if (isNativeButtonNodeType(node_.type) && !node_.text.empty())
				TextRenderer::layout(id_, availWidth_);
			else
				autosizeEmptyNode();
			positionAbsoluteChildren();
			applyRelativeOffsets();
			applyVirtualListContentHeight();
			return;
		}

		if (isDisplayGrid(node_.computedStyle())) {
			layoutGridChildren(scratch.children(), childCount, padWidth, padHeight, true);
			updateScrollContentSize();
			positionAbsoluteChildren();
			applyRelativeOffsets();
			applyVirtualListContentHeight();
			return;
		}

		if (layoutFloatChildren(scratch.children(), childCount, padWidth, padHeight, true)) {
			encloseFloatDescendants();
			updateScrollContentSize();
			positionAbsoluteChildren();
			positionFragmentedInlineChildren();
			applyRelativeOffsets();
			return;
		}
		if (layoutBlockChildren(scratch.children(), childCount, padWidth, padHeight, true)) {
			encloseFloatDescendants();
			updateScrollContentSize();
			positionAbsoluteChildren();
			applyRelativeOffsets();
			applyVirtualListContentHeight();
			return;
		}

		FlexLayoutPass flex(engine_, node_, scratch.children(), childCount, isRow, mainAvail, padWidth, padHeight, scratch.lines(), inlineRow);
		flex.measureChildren();
		if (inlineRow) {
			// An inline formatting context flows line boxes, not flex lines — see
			// FlexLayoutPass::layoutInlineFlow.
			flex.layoutInlineFlow(true);
		} else {
			flex.layoutLines(true);
		}
		encloseFloatDescendants();
		updateScrollContentSize();
		positionAbsoluteChildren();
		applyRelativeOffsets();
		applyVirtualListContentHeight();
	}

	void repositionChildren()
	{
		if (node_.type == NodeType::Text || node_.type == NodeType::Image) return;
#if GEA_CSS_WRITING_MODE
		if (const int mode = treeState().verticalWritingSeen ? verticalFlowMode() : 0) {
			VerticalFlow flow(id_, mode);
			repositionChildren();
			flow.finish();
			return;
		}
#endif
		invalidateInlineChildMetadata();
#if GEA_CSS_FIRST_LINE
		if (NodeRareData *rare = rareDataFor(id_)) rare->firstLineBackground.lineValid = false;
#endif
#if GEA_CSS_TABLES
		if (tableRole(node_.computedStyle()) == kTableRoleTable) {
			layoutTable(true);
			return;
		}
#endif
#if GEA_CSS_MULTICOL
		// A multicol container's content keeps the column width it was laid out in.
		const ColumnGeometry columns = columnGeometry();
		ColumnWidthScope columnWidth(node_, columns.count > 0 ? columns.width + boxInsets(node_.computedStyle(), true) : -1);
#endif

		const int padWidth = paddedWidth();
		const int padHeight = paddedHeight();
		const bool inlineRow = resolveInlineFormattingRow();
		const bool isRow = inlineRow || resolveRowDirection();
		const int mainAvail = isRow ? padWidth : padHeight;

		ScratchFrame scratch;
		if (!scratch.valid()) return;

		const int childCount = collectFormattingChildren(scratch.children(), kMaxChildren);
		if (childCount == 0 && !isDisplayGrid(node_.computedStyle())) {
			positionAbsoluteChildren();
			return;
		}

		if (isDisplayGrid(node_.computedStyle())) {
			layoutGridChildren(scratch.children(), childCount, padWidth, padHeight, false);
			positionAbsoluteChildren();
			applyRelativeOffsets();
			return;
		}

		if (layoutFloatChildren(scratch.children(), childCount, padWidth, padHeight, false)) {
			updateScrollContentSize();
			positionAbsoluteChildren();
			positionFragmentedInlineChildren();
			applyRelativeOffsets();
			return;
		}
		if (layoutBlockChildren(scratch.children(), childCount, padWidth, padHeight, false)) {
			positionAbsoluteChildren();
			applyRelativeOffsets();
			return;
		}

		FlexLayoutPass flex(engine_, node_, scratch.children(), childCount, isRow, mainAvail, padWidth, padHeight, scratch.lines(), inlineRow, true);
		flex.measureChildren();
		if (inlineRow) {
			flex.layoutInlineFlow(false);
		} else {
			flex.layoutLines(false);
		}
		positionAbsoluteChildren();
		applyRelativeOffsets();
	}

#if GEA_CSS_TABLES
	// A table row: a row part, or a run of other boxes in a row group or the
	// table that CSS wraps in an anonymous row (node -1: from `first` among the
	// children of `parent`).
	struct TableRow {
		int node, group, first, parent;
	};
	static constexpr int kTableRows = 128;

	static bool tableRowBoundary(const Node &node)
	{
		const int role = tableRole(node.computedStyle());
		return (role >= kTableRoleRowGroup && role <= kTableRoleRow) || role == kTableRoleCaption;
	}

	bool tableInFlow(int parent, int child) const
	{
		const Node &node = nodes_[child];
		return !isDisplayNone(node.computedStyle()) && !isOutOfFlowPosition(node.computedStyle().position) &&
		       !suppressAnonymousWhitespace(nodes_, parent, child);
	}

	// Rows in display order (CSS 2.2 17.2): header groups, the body rows and
	// groups in document order, then footer groups.
	int collectTableRows(TableRow *rows) const
	{
		int count = 0;
		auto addRows = [&](auto &&self, int parent, int group) -> void {
			for (int c = nodes_[parent].first_child; c >= 0 && count < kTableRows; c = nodes_[c].next_sibling) {
				if (!tableInFlow(parent, c)) continue;
				const int role = tableRole(nodes_[c].computedStyle());
				if (role == kTableRoleRow) rows[count++] = {c, group, c, parent};
				else if (role == kTableRoleRowGroup && group < 0) self(self, c, c);
				else if (!tableRowBoundary(nodes_[c])) {
					rows[count++] = {-1, group, c, parent};
					while (nodes_[c].next_sibling >= 0 && !tableRowBoundary(nodes_[nodes_[c].next_sibling])) c = nodes_[c].next_sibling;
				}
			}
		};
		auto addGroups = [&](int role) {
			for (int c = node_.first_child; c >= 0; c = nodes_[c].next_sibling)
				if (tableRole(nodes_[c].computedStyle()) == role && tableInFlow(id_, c)) addRows(addRows, c, c);
		};
		addGroups(kTableRoleHeaderGroup);
		addRows(addRows, id_, -1);
		addGroups(kTableRoleFooterGroup);
		return count;
	}

	// Calls fn for each box of a row: the children of a row part, or an
	// anonymous row's run up to the next row part.
	template <typename Fn>
	void forEachTableRowItem(const TableRow &row, Fn &&fn) const
	{
		const int parent = row.node >= 0 ? row.node : row.parent;
		for (int c = row.node >= 0 ? nodes_[row.node].first_child : row.first; c >= 0; c = nodes_[c].next_sibling) {
			if (row.node < 0 && c != row.first && tableRowBoundary(nodes_[c])) break;
			if (tableInFlow(parent, c)) fn(c);
		}
	}

	// A cell's min- (constraint 1) or max-content (2) border-box width (CSS 2.2
	// 17.5.2.2): its content measured as if its width were auto, a specified
	// width replacing the maximum but never below the minimum. Any other box
	// among cells is the content of an anonymous cell and keeps its own width
	// and margins.
	int measureTableCell(int item, int constraint)
	{
		Node &cell = nodes_[item];
		const auto &style = cell.computedStyle();
		auto measure = [&](int mode) {
			IntrinsicSizeScope scope(cell, mode, true);
			engine_.layoutNode(item, mode == 1 ? 1 : 32767, paddedHeight(), true);
			return static_cast<int>(cell.layout.width);
		};
		if (tableRole(style) != kTableRoleCell) return measure(constraint) + style.margin[1] + style.margin[3];
		FlexBasisScope automatic(cell, true, kUnset);
		if (constraint == 1 || style.width == kUnset) return measure(constraint);
		return std::max(measure(1), contentSizeToBorderSize(style, style.width, true));
	}

	// This table's measures from earlier in the open pass (gTableMeasures).
	// Copied in and out, since tables nested in cells take slots meanwhile.
	const TableMeasures *keptTableMeasures() const
	{
		if (!gLayoutPassOpen) return nullptr;
		for (const auto &kept : gTableMeasures)
			if (kept.table == id_ && kept.pass == gLayoutPassSerial) return &kept;
		return nullptr;
	}

	void keepTableMeasures(int columns, bool minimums, const int *minWidths, const int *maxWidths)
	{
		if (!gLayoutPassOpen) return;
		TableMeasures *slot = nullptr;
		for (auto &kept : gTableMeasures)
			if (kept.table == id_ && kept.pass == gLayoutPassSerial) slot = &kept;
		if (!slot) {
			slot = &gTableMeasures[gTableMeasuresNext];
			gTableMeasuresNext = (gTableMeasuresNext + 1) % 4;
		}
		slot->table = id_;
		slot->pass = gLayoutPassSerial;
		slot->columns = columns;
		slot->minimums = minimums;
		for (int c = 0; c < columns; ++c) {
			slot->min[c] = static_cast<std::int16_t>(std::min(minWidths[c], 32767));
			slot->max[c] = static_cast<std::int16_t>(std::min(maxWidths[c], 32767));
		}
	}

	// Each column's widest measure of its cells for one constraint.
	int measureTableColumns(const TableRow *rows, int rowCount, int constraint, int *widths)
	{
		int columns = 0;
		for (int r = 0; r < rowCount; ++r) {
			int column = 0;
			forEachTableRowItem(rows[r], [&](int item) {
				if (column >= kTableColumns) return;
				widths[column] = std::max(widths[column], measureTableCell(item, constraint));
				++column;
			});
			columns = std::max(columns, column);
		}
		return columns;
	}

	// Lays a cell out at exactly its column width; another box fills it.
	void layoutTableCell(int item, int width)
	{
		Node &cell = nodes_[item];
		const auto &style = cell.computedStyle();
		if (tableRole(style) != kTableRoleCell) {
			engine_.layoutNode(item, width, paddedHeight());
			return;
		}
		FlexBasisScope exact(cell, true, std::max(0, style.box_sizing ? width : width - boxInsets(style, true)));
		engine_.layoutNode(item, width, paddedHeight());
	}

	// Stretches a cell to its row and moves its content by vertical-align
	// (top, middle, bottom; baseline aligns as top). An auto-height cell's
	// laid-out height is its content's; otherwise the content's extent is
	// measured, which relative offsets in it may skew.
	void alignTableCell(Node &cell, int height)
	{
		const auto &style = cell.computedStyle();
		int content = cell.layout.height - boxInsets(style, false);
		if (hasExplicitHeight(cell)) {
			const int top = boxInset(style, 0);
			int bottom = top;
			for (int c = cell.first_child; c >= 0; c = nodes_[c].next_sibling) {
				const Node &child = nodes_[c];
				if (isDisplayNone(child.computedStyle()) || isOutOfFlowPosition(child.computedStyle().position)) continue;
				bottom = std::max<int>(bottom, child.layout.y + child.layout.height + child.computedStyle().margin[2]);
			}
			content = bottom - top;
		}
		const int room = height - boxInsets(style, false) - content;
		cell.layout.height = clampLayoutExtent(height);
		const int shift = room <= 0 ? 0 : style.vertical_align == 2 ? room : style.vertical_align == 3 ? room / 2 : 0;
		if (!shift) return;
		for (int c = cell.first_child; c >= 0; c = nodes_[c].next_sibling)
			if (!isOutOfFlowPosition(nodes_[c].computedStyle().position)) nodes_[c].layout.y += shift;
	}

	// position: relative on a table part. A percentage resolves against the
	// specified height of its parent, 0 when that is auto (CSS 2.2 10.5), and
	// against its width.
	void offsetTablePart(Node &part)
	{
		if (part.computedStyle().position != 2) return;
		const Node &parent = nodes_[part.parent];
		const int heightBasis = parent.computedStyle().height != kUnset ? parent.computedStyle().height : 0;
		if (hasPositionOffset<0>(part)) part.layout.y += resolvedPositionOffsetWithBasis<0>(part, heightBasis);
		else if (hasPositionOffset<2>(part)) part.layout.y -= resolvedPositionOffsetWithBasis<2>(part, heightBasis);
		if (hasPositionOffset<3>(part)) part.layout.x += resolvedPositionOffsetWithBasis<3>(part, parent.layout.width);
		else if (hasPositionOffset<1>(part)) part.layout.x -= resolvedPositionOffsetWithBasis<1>(part, parent.layout.width);
	}

	// CSS 2.2 section 17 for tables without spans. Columns take automatic widths
	// (17.5.2.2): the minimum and maximum content widths of their cells, grown
	// toward the table width. A table with an auto width shrinks to fit, and no
	// parent stretches it. Rows take their tallest cell or specified height, and
	// cells stretch to their row. Row groups and rows span the columns. border-
	// spacing separates the cells, and border-collapse: collapse removes it.
	// Captions sit above the rows, inside the table box. `assigned`: the table's
	// own size is already set (repositionChildren).
#if GEA_CSS_TABLES && GEA_CSS_SIDE_BORDERS && GEA_CSS_BORDER_RELIEF
	// CSS 2.2 17.6.2: in the collapsing border model the borders of the cells,
	// rows, row groups, columns, column groups and table meeting at each edge
	// resolve to one (17.6.2.1): a wider one wins, then by style (solid over
	// outset, groove, ridge, inset), then by origin (cell, row, row group,
	// column, column group, table), then the one nearer the top left. The
	// cells paint the result, an interior edge split between its two cells
	// and an outer edge whole; the other parts paint none.
	void collapseTableBorders(const TableRow *rows, int rowCount)
	{
		struct Candidate { CollapsedBorderSide border; int origin; };
		std::vector<std::vector<int>> cells(rowCount);
		int columns = 0;
		for (int r = 0; r < rowCount; ++r) {
			forEachTableRowItem(rows[r], [&](int item) {
				if (tableRole(nodes_[item].computedStyle()) == kTableRoleCell) cells[r].push_back(item);
			});
			columns = std::max(columns, static_cast<int>(cells[r].size()));
		}
		// Column and column group of each column.
		std::vector<int> columnNode(columns, -1), columnGroup(columns, -1);
		std::vector<bool> groupStart(columns, false), groupEnd(columns, false);
		{
			int c = 0;
			for (int child = node_.first_child; child >= 0 && c < columns; child = nodes_[child].next_sibling) {
				const int role = tableRole(nodes_[child].computedStyle());
				if (role == kTableRoleColumn) { columnNode[c] = child; groupStart[c] = groupEnd[c] = true; ++c; }
				else if (role == kTableRoleColumnGroup) {
					const int first = c;
					for (int col = nodes_[child].first_child; col >= 0 && c < columns; col = nodes_[col].next_sibling)
						if (tableRole(nodes_[col].computedStyle()) == kTableRoleColumn) { columnNode[c] = col; columnGroup[c] = child; ++c; }
					if (c == first) columnGroup[c++] = child;
					groupStart[first] = true;
					groupEnd[c - 1] = true;
				}
			}
		}
		std::vector<int> parts;
		auto cascaded = [&](int id, int side) {
			if (std::find(parts.begin(), parts.end(), id) == parts.end()) parts.push_back(id);
			return cascadedBorders(nodes_, id).cascaded[side];
		};
		auto wins = [](const Candidate &a, const Candidate &b) {
			const bool aNone = a.border.none, bNone = b.border.none;
			if (aNone != bNone) return bNone;
			if (a.border.width != b.border.width) return a.border.width > b.border.width;
			static constexpr int kRank[5] = {5, 2, 3, 1, 4};  // flat (solid), groove, ridge, inset, outset
			const int ra = kRank[std::min(a.border.relief & 7, 4)], rb = kRank[std::min(b.border.relief & 7, 4)];
			if (ra != rb) return ra > rb;
			return a.origin < b.origin;
		};
		auto resolve = [&](const std::vector<Candidate> &candidates) {
			CollapsedBorderSide none;
			none.none = true;
			Candidate best{none, 99};
			for (const auto &c : candidates) if (wins(c, best)) best = c;
			if (best.border.none) { best.border.width = 0; }
			return best.border;
		};
		enum { kCell = 0, kRow = 1, kGroup = 2, kColumn = 3, kColumnGroup = 4, kTable = 5 };
		auto rowGroup = [&](int r) { return rows[r].group; };
		auto horizontal = [&](int r, int c) {  // the edge above row r in column c
			std::vector<Candidate> list;
			if (r > 0 && c < static_cast<int>(cells[r - 1].size())) list.push_back({cascaded(cells[r - 1][c], 2), kCell});
			if (r < rowCount && c < static_cast<int>(cells[r].size())) list.push_back({cascaded(cells[r][c], 0), kCell});
			if (r > 0 && rows[r - 1].node >= 0) list.push_back({cascaded(rows[r - 1].node, 2), kRow});
			if (r < rowCount && rows[r].node >= 0) list.push_back({cascaded(rows[r].node, 0), kRow});
			if (r > 0 && rowGroup(r - 1) >= 0 && (r == rowCount || rowGroup(r) != rowGroup(r - 1))) list.push_back({cascaded(rowGroup(r - 1), 2), kGroup});
			if (r < rowCount && rowGroup(r) >= 0 && (r == 0 || rowGroup(r) != rowGroup(r - 1))) list.push_back({cascaded(rowGroup(r), 0), kGroup});
			if (r == 0 || r == rowCount) {
				const int side = r == 0 ? 0 : 2;
				if (columnNode[c] >= 0) list.push_back({cascaded(columnNode[c], side), kColumn});
				if (columnGroup[c] >= 0) list.push_back({cascaded(columnGroup[c], side), kColumnGroup});
				list.push_back({cascaded(id_, side), kTable});
			}
			return resolve(list);
		};
		auto vertical = [&](int r, int c) {  // the edge left of column c in row r
			std::vector<Candidate> list;
			const int count = static_cast<int>(cells[r].size());
			if (c > 0 && c - 1 < count) list.push_back({cascaded(cells[r][c - 1], 1), kCell});
			if (c < count) list.push_back({cascaded(cells[r][c], 3), kCell});
			if ((c == 0 || c == columns) && rows[r].node >= 0) list.push_back({cascaded(rows[r].node, c == 0 ? 3 : 1), kRow});
			if ((c == 0 || c == columns) && rowGroup(r) >= 0) list.push_back({cascaded(rowGroup(r), c == 0 ? 3 : 1), kGroup});
			if (c > 0 && columnNode[c - 1] >= 0) list.push_back({cascaded(columnNode[c - 1], 1), kColumn});
			if (c < columns && columnNode[c] >= 0) list.push_back({cascaded(columnNode[c], 3), kColumn});
			if (c > 0 && columnGroup[c - 1] >= 0 && groupEnd[c - 1]) list.push_back({cascaded(columnGroup[c - 1], 1), kColumnGroup});
			if (c < columns && columnGroup[c] >= 0 && groupStart[c]) list.push_back({cascaded(columnGroup[c], 3), kColumnGroup});
			if (c == 0 || c == columns) list.push_back({cascaded(id_, c == 0 ? 3 : 1), kTable});
			return resolve(list);
		};
		auto half = [](CollapsedBorderSide b, bool first) { b.width = first ? b.width / 2 : b.width - b.width / 2; return b; };
		for (int r = 0; r < rowCount; ++r)
			for (int c = 0; c < static_cast<int>(cells[r].size()); ++c) {
				CollapsedBorderSide sides[4] = {horizontal(r, c), vertical(r, c + 1), horizontal(r + 1, c), vertical(r, c)};
				if (r > 0) sides[0] = half(sides[0], false);
				if (r + 1 < rowCount) sides[2] = half(sides[2], true);
				if (c > 0) sides[3] = half(sides[3], false);
				if (c + 1 < columns) sides[1] = half(sides[1], true);
				writeCollapsedBorders(nodes_, cells[r][c], sides);
			}
		CollapsedBorderSide empty[4];
		for (int side = 0; side < 4; ++side) empty[side].none = true;
		for (const int part : parts)
			if (tableRole(nodes_[part].computedStyle()) != kTableRoleCell) writeCollapsedBorders(nodes_, part, empty);
	}
#endif

#if GEA_CSS_TABLES && GEA_CSS_SIDE_BORDERS && GEA_CSS_BORDER_RELIEF
	// A table that stopped collapsing gives its parts their cascaded borders
	// back, where the collapsing model's still stand.
	void restoreTableBorders(int part)
	{
		if (auto found = gCollapsedBorders.find(part); found != gCollapsedBorders.end()) {
			bool written = true;
			for (int side = 0; side < 4; ++side) written &= readBorderSide(nodes_[part].computedStyle(), side) == found->second.written[side];
			if (written) {
				ComputedStyle &style = nodes_[part].mutableStyle();
				for (int side = 0; side < 4; ++side) writeBorderSide(style, side, found->second.cascaded[side]);
			}
			gCollapsedBorders.erase(found);
		}
		if (part != id_ && tableRole(nodes_[part].computedStyle()) == kTableRoleCell) return;
		for (int c = nodes_[part].first_child; c >= 0; c = nodes_[c].next_sibling)
			if (tableRole(nodes_[c].computedStyle())) restoreTableBorders(c);
	}
#endif

	__attribute__((noinline)) void layoutTable(bool assigned)
	{
		TableRow rows[kTableRows];
		const int rowCount = collectTableRows(rows);
#if GEA_CSS_TABLES && GEA_CSS_SIDE_BORDERS && GEA_CSS_BORDER_RELIEF
		// Before the style is read below: this rewrites the table's borders.
		if (rstyle(node_.computedStyle()).border_collapse) collapseTableBorders(rows, rowCount);
		else if (!gCollapsedBorders.empty()) restoreTableBorders(id_);
#endif
		const auto &style = node_.computedStyle();
		const RareStyle &rs = rstyle(style);
		const int spacingX = rs.border_collapse ? 0 : rs.border_spacing_x;
		const int spacingY = rs.border_collapse ? 0 : rs.border_spacing_y;

		// Max-content widths first; the min-content ones matter only to a table
		// narrower than those.
		int minWidths[kTableColumns] = {}, maxWidths[kTableColumns] = {};
		int columns = 0;
		bool minimums = false;
		if (const TableMeasures *kept = keptTableMeasures()) {
			columns = kept->columns;
			minimums = kept->minimums;
			for (int c = 0; c < columns; ++c) {
				minWidths[c] = kept->min[c];
				maxWidths[c] = kept->max[c];
			}
		} else {
			columns = measureTableColumns(rows, rowCount, 2, maxWidths);
		}
		int minSum = 0, maxSum = 0;
		auto measureMinimums = [&] {
			if (!minimums) measureTableColumns(rows, rowCount, 1, minWidths);
			minimums = true;
			minSum = 0;
			for (int c = 0; c < columns; ++c) minSum += minWidths[c];
		};
		for (int c = 0; c < columns; ++c) maxSum += maxWidths[c];
		const int edgesX = boxInsets(style, true) + (columns ? (columns + 1) * spacingX : 0);
		if (!assigned) {
			int width = clampLayoutSize(node_, hasExplicitWidth(node_) ? node_.layout.width : std::min<int>(node_.layout.width, maxSum + edgesX), true);
			if (width < maxSum + edgesX) {
				measureMinimums();
				width = std::max(width, minSum + edgesX);
			}
			node_.layout.width = clampLayoutExtent(width);
		}
		const int available = std::max(0, node_.layout.width - edgesX);
		if (available < maxSum) measureMinimums();
		keepTableMeasures(columns, minimums, minWidths, maxWidths);
		int widths[kTableColumns] = {};
		int widthSum = 0;
		for (int c = 0; c < columns; ++c) {
			std::int64_t width = minWidths[c];
			if (available >= maxSum) width = maxSum > 0 ? maxWidths[c] + std::int64_t(available - maxSum) * maxWidths[c] / maxSum : available / columns;
			else if (available > minSum) width += std::int64_t(maxWidths[c] - minWidths[c]) * (available - minSum) / (maxSum - minSum);
			widths[c] = static_cast<int>(width);
			widthSum += widths[c];
		}
		if (columns && available > minSum) widths[columns - 1] += available - widthSum;

		int columnX[kTableColumns] = {};
		const int rowsLeft = boxInset(style, 3) + spacingX;
		int x = rowsLeft;
		for (int c = 0; c < columns; ++c) {
			columnX[c] = x;
			x += widths[c] + spacingX;
		}
		const int rowsWidth = columns ? x - spacingX - rowsLeft : 0;

		int y = boxInset(style, 0);
		for (int c = node_.first_child; c >= 0; c = nodes_[c].next_sibling) {
			if (tableRole(nodes_[c].computedStyle()) != kTableRoleCaption || !tableInFlow(id_, c)) continue;
			Node &caption = nodes_[c];
			const auto &margin = caption.computedStyle().margin;
			engine_.layoutNode(c, paddedWidth(), paddedHeight());
			caption.layout.x = boxInset(style, 3) + margin[3];
			caption.layout.y = y + margin[0];
			y += margin[0] + caption.layout.height + margin[2];
			offsetTablePart(caption);
		}
		// The overflow clip starts below the captions (overflowClipBounds).
		if (const int captions = y - boxInset(style, 0); captions > 0) ensureRareData(id_).tableCaptionBlock = captions;
		else if (NodeRareData *rare = rareDataFor(id_)) rare->tableCaptionBlock = 0;
		if (rowCount) y += spacingY;

		int group = -1, groupTop = 0;
		auto closeGroup = [&](int bottom) {
			if (group < 0) return;
			Node &part = nodes_[group];
			part.layout.x = rowsLeft;
			part.layout.y = groupTop;
			part.layout.width = clampLayoutExtent(rowsWidth);
			part.layout.height = clampLayoutExtent(bottom - groupTop);
			offsetTablePart(part);
		};
		for (int r = 0; r < rowCount; ++r) {
			const TableRow &row = rows[r];
			if (row.group != group) {
				closeGroup(y - spacingY);
				group = row.group;
				groupTop = y;
			}
			int height = 0, column = 0;
			forEachTableRowItem(row, [&](int item) {
				if (column >= columns) return;
				layoutTableCell(item, widths[column++]);
				const Node &cell = nodes_[item];
				const auto &margin = cell.computedStyle().margin;
				const int outer = tableRole(cell.computedStyle()) == kTableRoleCell ? 0 : margin[0] + margin[2];
				height = std::max<int>(height, cell.layout.height + outer);
			});
			if (row.node >= 0 && nodes_[row.node].computedStyle().height != kUnset)
				height = std::max(height, contentSizeToBorderSize(nodes_[row.node].computedStyle(), nodes_[row.node].computedStyle().height, false));
			// Table coordinates of the group's box and of the items' parent.
			const int groupX = group >= 0 ? rowsLeft : 0, groupY = group >= 0 ? groupTop : 0;
			const int parentX = row.node >= 0 ? rowsLeft : groupX, parentY = row.node >= 0 ? y : groupY;
			if (row.node >= 0) {
				Node &part = nodes_[row.node];
				part.layout.x = rowsLeft - groupX;
				part.layout.y = y - groupY;
				part.layout.width = clampLayoutExtent(rowsWidth);
				part.layout.height = clampLayoutExtent(height);
			}
			column = 0;
			forEachTableRowItem(row, [&](int item) {
				if (column >= columns) return;
				Node &cell = nodes_[item];
				const auto &margin = cell.computedStyle().margin;
				const bool part = tableRole(cell.computedStyle()) == kTableRoleCell;
				cell.layout.x = columnX[column++] - parentX + (part ? 0 : margin[3]);
				cell.layout.y = y - parentY + (part ? 0 : margin[0]);
				if (part) alignTableCell(cell, height);
				offsetTablePart(cell);
			});
			if (row.node >= 0) offsetTablePart(nodes_[row.node]);
			y += height + spacingY;
		}
		closeGroup(y - spacingY);

		const int height = y + boxInset(style, 2);
		if (assigned || hasExplicitHeight(node_)) node_.layout.height = clampLayoutExtent(std::max<int>(node_.layout.height, height));
		else node_.layout.height = clampLayoutExtent(clampLayoutSize(node_, height, false));
		updateScrollContentSize();
		positionAbsoluteChildren();
	}
#endif

	struct ColumnGeometry {
		int count = 0, width = 0, gap = 0;
	};

#if GEA_CSS_MULTICOL
	// CSS Multi-column 3.4: the used column count and width of a multicol
	// container. count 0: not a multicol container.
	ColumnGeometry columnGeometry() const
	{
		ColumnGeometry g;
		if (!isMulticolContainer(node_)) return g;
		const RareStyle &rs = rstyle(node_.computedStyle());
		const int available = paddedWidth();
		g.gap = multicolGap(node_, available);
		int count = rs.column_count;
		if (rs.column_width > 0) {
			const int fit = std::max(1, (available + g.gap) / (rs.column_width + g.gap));
			count = count > 0 ? std::min(count, fit) : fit;
		}
		g.count = std::max(1, count);
		g.width = std::max(1, (available - (g.count - 1) * g.gap) / g.count);
		return g;
	}

	// Lays content out in a narrower border box, restoring the width after.
	struct ColumnWidthScope {
		Node &node;
		int16_t width;
		ColumnWidthScope(Node &n, int columnWidth) : node(n), width(n.layout.width)
		{
			if (columnWidth >= 0) n.layout.width = clampLayoutExtent(columnWidth);
		}
		~ColumnWidthScope() { node.layout.width = width; }
	};

	// A multicol container lays its content out as one column (the flow
	// thread) of the column width; painting slices it into column boxes (see
	// RenderRecorder). Column height follows a definite height under
	// column-fill: auto, else balances the flow without cutting a line box.
	void layoutColumns(const ColumnGeometry &g)
	{
		const int insetsX = boxInsets(node_.computedStyle(), true);
		const int insetsY = boxInsets(node_.computedStyle(), false);
		const bool definite = hasExplicitHeight(node_);
		const int given = paddedHeight();
		int flow = 0;
		{
			ColumnWidthScope columnWidth(node_, g.width + insetsX);
			layoutContent();
			if (node_.first_child >= 0) updateScrollContentSize();
			flow = node_.first_child >= 0 ? std::max(0, node_.layout.scroll_content_height - insetsY) : 0;
		}
		const int flags = rstyle(node_.computedStyle()).line_clamp_flags;
		// Forced column breaks (break-before / break-after: column) between the
		// container's children before its first spanner start new columns.
		std::vector<int> breakChildren;  // first child of each later segment
		int columnSetEnd = flow;         // where the first spanner ends the column set
		{
			bool breakAfter = false;
			for (int c = node_.first_child; c >= 0; c = nodes_[c].next_sibling) {
				const Node &child = nodes_[c];
				if (isLayoutExcluded(child) || isOutOfFlowPosition(child.computedStyle().position) || child.computedStyle().float_side ||
				    (child.type == NodeType::Text && child.layout.height == 0)) continue;
				if (rstyle(child.computedStyle()).line_clamp_flags & 64) {
					columnSetEnd = std::max(0, child.layout.y - child.computedStyle().margin[0] - boxInset(node_.computedStyle(), 0));
					break;
				}
				const int breaks = rstyle(child.computedStyle()).break_flags;
				if ((breakAfter || (breaks & 1)) && c != node_.first_child) breakChildren.push_back(c);
				breakAfter = (breaks & 2) != 0;
			}
		}
		int forcedHeight = 0;
		if (!breakChildren.empty()) {
			// Segment lengths, then the shortest column height that fits them
			// into the columns, each segment starting a column.
			const int top = boxInset(node_.computedStyle(), 0);
			std::vector<int> lengths;
			int start = 0;
			for (const int c : breakChildren) {
				const int at = std::max(start, nodes_[c].layout.y - nodes_[c].computedStyle().margin[0] - top);
				lengths.push_back(at - start);
				start = at;
			}
			lengths.push_back(std::max(0, columnSetEnd - start));
			int tallest = 1;
			for (const int length : lengths) tallest = std::max(tallest, length);
			auto columnsFor = [&](int height) {
				int columns = 0;
				for (const int length : lengths) columns += std::max(1, (length + height - 1) / height);
				return columns;
			};
			int lo = 1, hi = tallest;
			if (columnsFor(hi) <= g.count) {
				while (lo < hi) {
					const int mid = lo + (hi - lo) / 2;
					(columnsFor(mid) <= g.count ? hi : lo) = mid + (columnsFor(mid) <= g.count ? 0 : 1);
				}
			}
			forcedHeight = hi;
			if (definite && (flags & 16)) forcedHeight = std::max(1, given);
			// Each segment moves down to the start of the column after the last.
			int shift = 0, end = 0;
			std::size_t next = 0;
			for (int c = node_.first_child; c >= 0; c = nodes_[c].next_sibling) {
				if (next < breakChildren.size() && c == breakChildren[next]) {
					const int at = nodes_[c].layout.y - nodes_[c].computedStyle().margin[0] - top + shift;
					const int column = std::max(1, (std::max(at, end) + forcedHeight - 1) / forcedHeight);
					shift += column * forcedHeight - at;
					++next;
				}
				nodes_[c].layout.y = clampInt16(nodes_[c].layout.y + shift);
				end = std::max(end, nodes_[c].layout.y + nodes_[c].layout.height + nodes_[c].computedStyle().margin[2] - top);
			}
			flow += shift;
		}
		// With continue: discard the first spanner ends the only column set
		// shown (isMulticolContainer): it and the content after it balance no
		// columns and are discarded below.
		if (flags & 32)
			for (int c = node_.first_child; c >= 0; c = nodes_[c].next_sibling)
				if (rstyle(nodes_[c].computedStyle()).line_clamp_flags & 64) {
					flow = std::min(flow, std::max(0, nodes_[c].layout.y - nodes_[c].computedStyle().margin[0] - boxInset(node_.computedStyle(), 0)));
					break;
				}
		int height = forcedHeight > 0 ? forcedHeight : definite && (flags & 16) ? given : balancedColumnHeight(flow, g.count);
		if (definite) height = std::min(height, given);
		height = std::max(1, height);
		if (!definite) node_.layout.height = clampLayoutExtent(clampLayoutSize(node_, height + insetsY, false));
		// Overflow columns follow the last column box; continue: discard drops them.
		int used = std::max(1, (flow + height - 1) / height);
		if (flags & 32) used = std::min(used, g.count);
#if GEA_CSS_LINE_CLAMP
		// The discarded content follows the clamp point that ends the last
		// column box, which takes the block ellipsis like a line clamp's.
		if (flags & 32) {
			clearLineClamp(nodes_, id_);
			LineClampWalk walk{nodes_, 0, true, boxInset(node_.computedStyle(), 0) + used * height};
			walkLineClamp(walk, id_, 0);
			if (walk.clamped && (flags & 2) && walk.lastRun >= 0) nodes_[walk.lastRun].layout.line_clamp_hidden |= 2;
		}
#endif
		ensureRareData(id_).multicol = MulticolLayout{clampInt16(g.width), clampInt16(g.gap), clampInt16(height), clampInt16(used), true, (flags & 32) != 0};
#if GEA_CSS_SCROLLING
		node_.layout.scroll_content_width = clampInt16(std::max<int>(node_.layout.width, insetsX + used * (g.width + g.gap) - g.gap));
		node_.layout.scroll_content_height = node_.layout.height;
#endif
	}

	// The shortest column height that fits the flow into `count` columns with
	// no column boundary cutting a line box or a replaced element.
	int balancedColumnHeight(int flow, int count) const
	{
		if (count <= 1 || flow <= 0) return flow;
		std::vector<std::pair<int, int>> units;
		collectMonolithicUnits(id_, -boxInset(node_.computedStyle(), 0), units);
		for (int height = (flow + count - 1) / count; height < flow; ++height) {
			bool fits = true;
			for (const auto &unit : units) {
				const int column = unit.first / height;
				if (column < count - 1 && unit.second > (column + 1) * height) { fits = false; break; }
			}
			if (fits) return height;
		}
		return flow;
	}

	void collectMonolithicUnits(int parent, int originY, std::vector<std::pair<int, int>> &units) const
	{
		for (int id = nodes_[parent].first_child; id >= 0; id = nodes_[id].next_sibling) {
			const Node &child = nodes_[id];
			if (isDisplayNone(child.computedStyle()) || isOutOfFlowPosition(child.computedStyle().position)) continue;
			const int top = originY + child.layout.y;
			if (child.type == NodeType::Text) {
				const int advance = TextRenderer::measureHeight("X", child.computedStyle().font_id, child.computedStyle().font_size, 0, child.computedStyle().line_height);
				const int inner = child.layout.height - boxInsets(child.computedStyle(), false);
				const int lines = advance > 0 ? std::max(1, (inner + advance - 1) / advance) : 1;
				for (int line = 0; line < lines; ++line) {
					const int lineTop = top + boxInset(child.computedStyle(), 0) + line * advance;
					units.emplace_back(lineTop, std::min(lineTop + advance, top + child.layout.height));
				}
			} else if (child.type == NodeType::Image) {
				units.emplace_back(top, top + child.layout.height);
			} else {
				collectMonolithicUnits(id, top, units);
			}
		}
	}
#endif

	bool containsChildMargins() const
	{
		// A stable border box is not sufficient for isolated relayout: child
		// margins can change an ancestor's position/size through either edge.
		// Check the boundary itself, so removing the last collapsing child is
		// handled as well as introducing or resizing one.
		const bool horizontal = writingMode(node_) != 0;
		return !blockBox(node_) || establishesBlockContext(node_) ||
		    (boxInset(node_.computedStyle(), blockMarginSide(false)) > 0 &&
		     (boxInset(node_.computedStyle(), blockMarginSide(true)) > 0 ||
		      (horizontal ? hasExplicitWidth(node_) : hasExplicitHeight(node_)) ||
		      (horizontal ? node_.computedStyle().min_width : node_.computedStyle().min_height) > 0));
	}

private:
	void invalidateInlineChildMetadata()
	{
		for (int child = node_.first_child; child >= 0; child = nodes_[child].next_sibling) {
			NodeRareData *rare = rareDataFor(child);
			if (!rare) continue;
			rare->inlineStaticPosition.valid = false;
#if GEA_CSS_FIRST_LINE
			rare->firstLineFragment.valid = false;
#endif
		}
	}

	bool splitInlineChildren_ = false;
	bool assignedWidth_ = false;
#if GEA_CSS_FLOATS
	// CSS 2.2 9.5: a float inside an inline box is placed by the enclosing
	// block's float context, not by the inline box. Lists the floats below
	// `box`, through nested inline boxes, as those before the box's first
	// in-flow content and those after it.
	void inlineFloats(int box, int *leading, int &leads, int *trailing, int &trails, int capacity, bool &content) const
	{
		for (int c = nodes_[box].first_child; c >= 0; c = nodes_[c].next_sibling) {
			const Node &child = nodes_[c];
			const auto &style = child.computedStyle();
			if (isDisplayNone(style) || isOutOfFlowPosition(style.position)) continue;
			if (style.float_side) {
				int *list = content ? trailing : leading;
				int &n = content ? trails : leads;
				if (n < capacity) list[n++] = c;
			} else if (child.type == NodeType::Text) content = content || child.text.find_first_not_of(" \t\r\n\f") != std::string::npos;
			else if (inlineBoxView(child) && !isAtomicInline(style) && !isLineBreak(child)) inlineFloats(c, leading, leads, trailing, trails, capacity, content);
			else content = true;
		}
	}
#endif

	// An inline box flows its other content; the enclosing block places its
	// floats (inlineFloats).
	bool hoistsFloats() const
	{
		return GEA_CSS_FLOATS && inlineBoxView(node_) && !isAtomicInline(node_.computedStyle());
	}

	int collectFormattingChildren(int *children, int capacity)
	{
		if (node_.computedStyle().display != kDisplayBlock || node_.computedStyle().flex_direction_explicit) {
			int count = engine_.collectChildren(id_, children, capacity, true);
#if GEA_CSS_FLOATS
			if (hoistsFloats()) {
				int kept = 0;
				for (int i = 0; i < count; ++i)
					if (!nodes_[children[i]].computedStyle().float_side) children[kept++] = children[i];
				count = kept;
			}
#endif
			return count;
		}
		int count = 0;
		auto collect = [&](auto &&self, int parent) -> void {
			for (int c = nodes_[parent].first_child; c >= 0; c = nodes_[c].next_sibling) {
				Node &child = nodes_[c];
				if (isLayoutExcluded(child) || isOutOfFlowPosition(child.computedStyle().position) || suppressAnonymousWhitespace(nodes_, parent, c)) continue;
#if GEA_CSS_FLOATS
				if (child.computedStyle().float_side && hoistsFloats()) continue;
#endif
				if (splitInlineWrapper(nodes_, c)) {
					splitInlineChildren_ = true;
					child.layout.x = child.layout.y = child.layout.width = child.layout.height = 0;
#if GEA_CSS_SCROLLING
					child.layout.scroll_content_width = child.layout.scroll_content_height = 0;
#endif
					engine_.invalidateMemo(c);
					self(self, c);
					continue;
				}
#if GEA_CSS_FLOATS
				// A decorated inline box keeps its box (splitInlineWrapper); its
				// floats join this list beside it, leading ones first.
				constexpr int kHoisted = 8;
				int leading[kHoisted], trailing[kHoisted];
				int leads = 0, trails = 0;
				bool content = false;
				if (child.first_child >= 0 && inlineBoxView(child) && !isAtomicInline(child.computedStyle()) && !child.computedStyle().float_side)
					inlineFloats(c, leading, leads, trailing, trails, kHoisted, content);
				for (int k = 0; k < leads && count < capacity; ++k) children[count++] = leading[k];
#endif
				if (count < capacity) children[count++] = c;
#if GEA_CSS_FLOATS
				for (int k = 0; k < trails && count < capacity; ++k) children[count++] = trailing[k];
#endif
			}
		};
		collect(collect, id_);
		deferUnbreakableFloats(children, count);
		return count;
	}

	// True when a line may end just before children[k]: at a block or line
	// start, or after a soft wrap opportunity. Whitespace-only nowrap text
	// collapses into its neighbours, so the search continues through it.
	bool softWrapBefore(const int *children, int k) const
	{
		for (int prev = k - 1; prev >= 0; --prev) {
			const Node &item = nodes_[children[prev]];
			if (item.computedStyle().float_side) continue;
			if (blockBox(item) || isLineBreak(item) || FlexLayoutPass::trailingSoftWrap(item)) return true;
			const int run = FlexLayoutPass::edgeTextRun(item, true);
			if (nodes_[run].text.find_first_not_of(" \t\r\n\f") != std::string::npos) return false;
		}
		return true;
	}

	// Floats end inline runs in this layout, so a float anchored where the line
	// cannot break (inside a word or nowrap text) would split its line. CSS
	// places such a float after the line holding its anchor instead: move it,
	// with any floats beside it, to the next soft wrap opportunity.
	void deferUnbreakableFloats(int *children, int count) const
	{
		for (int k = 0; k < count; ++k) {
			if (!nodes_[children[k]].computedStyle().float_side) continue;
			int group = k + 1;
			while (group < count && nodes_[children[group]].computedStyle().float_side) ++group;
			int target = group;
			if (!softWrapBefore(children, k)) {
				while (target < count) {
					const Node &item = nodes_[children[target]];
					if (item.computedStyle().float_side || blockBox(item) || isLineBreak(item) || FlexLayoutPass::leadingSoftWrap(item)) break;
					if (FlexLayoutPass::trailingSoftWrap(nodes_[children[target++]])) break;
				}
			}
			if (target > group) std::rotate(children + k, children + group, children + target);
			k = target - 1;
		}
	}

	struct FloatBox { int left, top, right, bottom, side; };
	// One exclusion space for the entire BFC, including ordinary wrappers.
	// Coordinates exclude relative-position offsets. Clearance is used layout
	// state, not a consequence of merely authoring a non-none clear value.
	struct FloatContext {
		std::vector<FloatBox> boxes;
		std::vector<int> cleared;
		int lastTop = 0;
		// A block formatting context tried before its own margin, with the
		// floats of its wrapper's hypothetical top beside it (marginChainResolver),
		// and the one those floats pushed down.
		int pushCandidate = -1, pushedCandidate = -1;
		bool hasClearance(int id) const { return std::find(cleared.begin(), cleared.end(), id) != cleared.end(); }
		void uncleared(int id) { cleared.erase(std::find(cleared.begin(), cleared.end(), id)); }
	};
	FloatContext *floatContext_ = nullptr;

	struct CollapsedMargin {
		int positive = 0, negative = 0;
		bool trimmed = false;
		void add(int value) { positive = std::max(positive, value); negative = std::min(negative, value); }
		void add(CollapsedMargin other) { add(other.positive); add(other.negative); trimmed |= other.trimmed; }
		int value() const { return trimmed ? 0 : positive + negative; }
	};

	// A block-level box of this container: a block view, or a replaced box
	// displayed as a block, which stacks among blocks and shares their margin
	// rules (CSS 2.2 9.2.1, 8.3.1).
	bool blockBox(const Node &n) const
	{
		if (isLayoutExcluded(n)) return false;
		return blockLevelView(n) || (n.type == NodeType::Image && !LayoutEngine::isInlineLevelNode(n));
	}

	bool flowChild(int parent, int child) const
	{
		return !isLayoutExcluded(nodes_[child]) && !isOutOfFlowPosition(nodes_[child].computedStyle().position) &&
		    !nodes_[child].computedStyle().float_side && !suppressAnonymousWhitespace(nodes_, parent, child);
	}

	// Whether a float lies below `parent` within its formatting context.
	bool subtreeHasFloat(int parent) const
	{
		for (int c = nodes_[parent].first_child; c >= 0; c = nodes_[c].next_sibling) {
			const Node &child = nodes_[c];
			if (isDisplayNone(child.computedStyle()) || isOutOfFlowPosition(child.computedStyle().position)) continue;
			if (child.computedStyle().float_side || (!establishesBlockContext(child) && subtreeHasFloat(c))) return true;
		}
		return false;
	}

	// The in-flow descendant that settles the hypothetical top of block `id`
	// (CSS 2.2 8.3.1): the first one, reached through boxes whose top margins
	// adjoin, that does not collapse through. -1 when inline content or a
	// block with a separating top edge settles it instead. `floats` reports a
	// float met before it, which was placed at that hypothetical top.
	int marginChainResolver(int id, bool &floats) const
	{
		for (;;) {
			int next = -1;
			bool stop = false;
			visitFormattingChildren(nodes_, id, [&](int c) {
				if (next >= 0 || stop) return;
				const auto &style = nodes_[c].computedStyle();
				if (!flowChild(nodes_[c].parent, c)) {
					if (style.float_side && !isDisplayNone(style) && !isOutOfFlowPosition(style.position)) floats = true;
					return;
				}
				if (!blockBox(nodes_[c])) stop = true;
				else if (collapsesThrough(c)) floats = floats || subtreeHasFloat(c);
				else next = c;
			});
			if (next < 0) return -1;
			if (establishesBlockContext(nodes_[next])) return next;
			if (!collapsesWithChildren(next, false)) return -1;
			id = next;
		}
	}

	// A non-normal align-content makes a block container a BFC root (CSS Align 3
	// 5.1), just like display: flow-root and a line-clamp container.
	bool establishesBlockContext(const Node &n) const
	{
		// Tables and cells are block formatting context roots (CSS 2.2 9.4.1);
		// floats reach no other table part either, since the table places it.
		return n.parent < 0 || isOutOfFlowPosition(n.computedStyle().position) || n.computedStyle().float_side ||
		    n.computedStyle().display != kDisplayBlock || isFlowRoot(n.computedStyle()) || tableRole(n.computedStyle()) ||
		    (blockBox(n) && n.computedStyle().align_content != 0) || clampsLines(n) ||
		    overflowEstablishesContext(n.computedStyle()) || isMulticolContainer(n) ||
		    (n.parent >= 0 && (nodes_[n.parent].computedStyle().display == kDisplayFlex || isDisplayGrid(nodes_[n.parent].computedStyle()) ||
		                      writingMode(n) != writingMode(nodes_[n.parent]))) ||
		    verticalFlowRoot(static_cast<int>(&n - nodes_));
	}

	void encloseFloatDescendants()
	{
		if (node_.computedStyle().display != kDisplayBlock || hasExplicitHeight(node_) || !establishesBlockContext(node_)) return;
		int bottom = node_.layout.height - boxInset(node_.computedStyle(), 2);
		// With floats absent, no descendant can extend this bound. Keep the
		// final height clamp without walking the same subtree at every ancestor.
#if GEA_CSS_FLOATS
		// CSS 2.2 10.6.7 includes floats through ordinary wrappers, but never
		// crosses another formatting context. Child layout is still relative;
		// offsets below the first level have already been applied by its parent.
		auto visit = [&](auto &&self, int parent, int y) -> void {
			for (int id = nodes_[parent].first_child; id >= 0; id = nodes_[id].next_sibling) {
				const Node &child = nodes_[id];
				if (isLayoutExcluded(child) || isOutOfFlowPosition(child.computedStyle().position)) continue;
				int top = y + child.layout.y;
				if (parent != id_ && child.computedStyle().position == 2) {
					LayoutNodePass owner(engine_, parent, 0, 0);
					if (hasPositionOffset<0>(child)) top -= owner.resolvedRelativePositionOffset<0>(child);
					else if (hasPositionOffset<2>(child)) top += owner.resolvedRelativePositionOffset<2>(child);
				}
				if (child.computedStyle().float_side) bottom = std::max(bottom, top + child.layout.height + child.computedStyle().margin[2]);
				else if (!establishesBlockContext(child)) self(self, id, top);
			}
		};
		visit(visit, id_, 0);
#endif
		node_.layout.height = clampBorderSize(engine_, node_, bottom + boxInset(node_.computedStyle(), 2), false);
	}

	int blockMarginSide(bool end) const
	{
		if (writingMode(node_) == 0) return end ? 2 : 0;
		return gridAxisReversed(node_, true) != end ? 1 : 3;
	}

	bool collapsesThrough(int id) const
	{
		const Node &n = nodes_[id];
		const bool horizontal = writingMode(node_) != 0;
		if (!blockBox(n) || establishesBlockContext(n) || (horizontal ? n.layout.width : n.layout.height) != 0 ||
		    (horizontal ? n.computedStyle().min_width : n.computedStyle().min_height) > 0 || boxInsets(n.computedStyle(), horizontal)) return false;
		bool through = true;
		visitFormattingChildren(nodes_, id, [&](int c) {
			if (flowChild(nodes_[c].parent, c) && ((floatContext_ && floatContext_->hasClearance(c)) || !collapsesThrough(c))) through = false;
		});
		return through;
	}

	bool collapsesWithChildren(int id, bool bottom) const
	{
		const Node &n = nodes_[id];
		const bool horizontal = writingMode(node_) != 0;
		if (!blockBox(n) || establishesBlockContext(n) || boxInset(n.computedStyle(), blockMarginSide(bottom))) return false;
		if (bottom && ((horizontal ? hasExplicitWidth(n) : hasExplicitHeight(n)) ||
		    isIntrinsicSizeExpression(horizontal ? n.computedStyle().width_expression : n.computedStyle().height_expression) ||
		    (horizontal ? n.computedStyle().min_width : n.computedStyle().min_height) > 0)) return false;
		int edge = -1;
		visitFormattingChildren(nodes_, id, [&](int c) {
			if (!flowChild(nodes_[c].parent, c) || (edge >= 0 && !bottom)) return;
			edge = c;
		});
		return edge >= 0 && blockBox(nodes_[edge]) &&
		    !(floatContext_ && floatContext_->hasClearance(edge) && (!bottom || collapsesThrough(edge)));
	}

	CollapsedMargin edgeMargin(int id, bool bottom, bool separateBottom = false) const
	{
		const Node &n = nodes_[id];
		CollapsedMargin margin;
		margin.add(n.computedStyle().margin[blockMarginSide(bottom)]);
		CollapsedMargin descendants;
		if (!separateBottom && collapsesThrough(id)) {
			margin.add(n.computedStyle().margin[blockMarginSide(!bottom)]);
			visitFormattingChildren(nodes_, id, [&](int c) {
				if (flowChild(nodes_[c].parent, c)) descendants.add(childEdgeMargin(id, c, false));
			});
		} else if (collapsesWithChildren(id, bottom)) {
			bool stop = false;
			visitFormattingChildren(nodes_, id, [&](int c) {
				if (stop || !flowChild(nodes_[c].parent, c)) return;
				if (!blockBox(nodes_[c]) || (floatContext_ && floatContext_->hasClearance(c) && (!bottom || collapsesThrough(c)))) { stop = true; return; }
				descendants.add(childEdgeMargin(id, c, bottom));
				if (!collapsesThrough(c)) stop = true;
			}, bottom);
		}
		if (!descendants.trimmed) margin.add(descendants);
		return margin;
	}

	// Whether this edge belongs to the collapsed group adjoining a container
	// boundary. Floats and positioned children do not consume that boundary;
	// inline content and non-empty blocks do.
	bool trimmedBlockEdge(int owner, int id, bool bottom) const
	{
		const Node &container = nodes_[owner];
		const int trim = (GEA_CSS_MARGIN_TRIM ? rstyle(container.computedStyle()).margin_trim : 0);
		if (!(trim & 3) || container.computedStyle().display != kDisplayBlock || container.computedStyle().flex_direction_explicit || !blockBox(nodes_[id])) return false;
		for (bool end : {false, true}) {
			if (!(trim & (end ? 2 : 1)) || (end != bottom && !collapsesThrough(id))) continue;
			bool adjacent = true, found = false;
			visitFormattingChildren(nodes_, owner, [&](int child) {
				if (found || !adjacent || !flowChild(nodes_[child].parent, child)) return;
				if (child == id) { found = true; return; }
				if (!collapsesThrough(child) || (floatContext_ && floatContext_->hasClearance(child))) adjacent = false;
			}, end);
			if (found && adjacent) return true;
		}
		return false;
	}

	CollapsedMargin childEdgeMargin(int owner, int id, bool bottom, bool separateBottom = false) const
	{
		auto margin = edgeMargin(id, bottom, separateBottom);
		margin.trimmed = trimmedBlockEdge(owner, id, bottom);
		return margin;
	}

	// The exact border-box height of a box sized by a plain percentage of
	// `basis`, or -1 when its integer height is already exact (lengths, auto,
	// calc(), or min/max clamping).
	double exactPercentHeight(const Node &child, int basis) const
	{
		const auto &s = child.computedStyle();
		if (s.height_percent == kUnset || s.height != kUnset || s.height_expression >= 0 ||
		    percentageHeightDependsOnIntrinsicSize(child) || flexBasisScope(child, false) || intrinsicSizeScope(child, false)) return -1;
		const int insets = s.box_sizing == 0 ? boxInsets(s, false) : 0;
		if (resolvePercentSize(basis, s.height_percent) + insets != child.layout.height) return -1;
		return static_cast<double>(basis) * s.height_percent / 1000.0 + insets;
	}

	// Where a block-level box sits in the free inline space of its horizontal
	// container: auto margins take it (CSS 2.2 10.3.3); then a justify-self
	// other than auto, normal or stretch (CSS Align 3, 6.1); otherwise it
	// starts at the container's start edge.
	int blockInlineOffset(const Node &child, int slack) const
	{
		const bool autoLeft = child.computedStyle().margin_auto & (1 << 3), autoRight = child.computedStyle().margin_auto & (1 << 1);
		if (autoLeft || autoRight) return slack > 0 && autoLeft ? (autoRight ? slack / 2 : slack) : 0;
		const int self = (GEA_CSS_JUSTIFY_SELF ? rstyle(child.computedStyle()).justify_self : -1);
		if (const int justify = self >= 0 ? self : node_.computedStyle().justify_items; justify > 0) {
			const int used = usedGridAlignment(node_, child, justify, slack, true);
			return used == 1 ? roundedHalf(slack) : used == 2 ? slack : 0;
		}
		return rightToLeft(node_) ? slack : 0;
	}

	bool layoutBlockChildren(int *children, int count, int contentWidth, int contentHeight, bool autosize)
	{
		if (node_.computedStyle().display != kDisplayBlock || node_.computedStyle().flex_direction_explicit) return false;
		const bool vertical = writingMode(node_) != 0;
		for (int i = 0; i < count; ++i)
			if (!blockBox(nodes_[children[i]]) || nodes_[children[i]].computedStyle().float_side) return false;
		if (vertical) {
			const bool measureInline = autosize && !hasExplicitHeight(node_) && node_.parent >= 0;
			int intrinsicHeight = 0;
			for (int i = 0; i < count; ++i) {
				engine_.layoutNode(children[i], contentWidth, contentHeight);
				const Node &child = nodes_[children[i]];
				intrinsicHeight = std::max(intrinsicHeight, child.layout.height + child.computedStyle().margin[0] + child.computedStyle().margin[2]);
			}
			if (measureInline) {
				node_.layout.height = clampLayoutSize(node_, intrinsicHeight + boxInsets(node_.computedStyle(), false), false);
				contentHeight = paddedHeight();
			}
			for (int i = 0; i < count; ++i) {
				const int id = children[i]; Node &child = nodes_[id];
				if (measureInline) engine_.layoutNode(id, contentWidth, contentHeight);
				if (!hasExplicitHeight(child) && !isIntrinsicSizeExpression(child.computedStyle().height_expression) && writingMode(child) != 0 &&
				    child.type != NodeType::Image && !(preferredRatio(child) > 0 && hasExplicitWidth(child))) {
					const int height = clampLayoutSize(child, std::max(0, contentHeight - child.computedStyle().margin[0] - child.computedStyle().margin[2]), false);
					if (child.layout.height != height) {
						child.layout.height = clampLayoutExtent(height); engine_.repositionChildren(id);
					}
				}
				const int slack = contentHeight - child.layout.height - child.computedStyle().margin[0] - child.computedStyle().margin[2];
				const bool autoTop = child.computedStyle().margin_auto & 1, autoBottom = child.computedStyle().margin_auto & 4;
				int offset = slack > 0 && autoTop ? (autoBottom ? slack / 2 : slack) : 0;
				if (!autoTop && !autoBottom && gridAxisReversed(node_, false)) offset = slack;
				child.layout.y = boxInset(node_.computedStyle(), 0) + child.computedStyle().margin[0] + offset;
			}
		} else {
			// Measure content before assigning the normal-flow fill width. A flex
			// item, float, or absolute box can use this intrinsic width; its parent
			// assigns the final width and calls repositionChildren afterwards.
			const bool measureIntrinsic = autosize && (node_.parent >= 0 || node_.computedStyle().float_side || intrinsicWidthConstraint(node_)) && !hasExplicitWidth(node_);
			// This horizontal formatting context fills the inline size of
			// parallel children. An orthogonal child's width is its block size;
			// a replaced box keeps its own unless it asks to stretch (CSS 2.2
			// 10.3.4).
			auto fillsWidth = [&](const Node &child) {
				return !hasExplicitWidth(child) && !isIntrinsicSizeExpression(child.computedStyle().width_expression) && writingMode(child) == 0 &&
				    (child.type != NodeType::Image || child.computedStyle().width_expression == kSizeStretch) &&
				    !(preferredRatio(child) > 0 && hasExplicitHeight(child)) && tableRole(child.computedStyle()) != kTableRoleTable;
			};
			int intrinsicWidth = 0;
			// Decided once per child, before its first layout, for both loops.
			std::bitset<kMaxChildren> fills;
			for (int i = 0; i < count; ++i) {
				const int id = children[i];
				fills[i] = fillsWidth(nodes_[id]);
				gAssignedWidth = !measureIntrinsic && fills[i];
				engine_.layoutNode(id, contentWidth, contentHeight, measureIntrinsic);
				const Node &child = nodes_[id];
				intrinsicWidth = std::max(intrinsicWidth, child.layout.width + child.computedStyle().margin[1] + child.computedStyle().margin[3]);
			}
			if (measureIntrinsic) {
				node_.layout.width = clampLayoutSize(node_, intrinsicWidth + boxInsets(node_.computedStyle(), true), true);
				contentWidth = paddedWidth();
			}
			for (int i = 0; i < count; ++i) {
				const int id = children[i];
				Node &child = nodes_[id];
				if (measureIntrinsic) {
					gAssignedWidth = fills[i];
					engine_.layoutNode(id, contentWidth, contentHeight);
				}
				if (fills[i]) {
					const int width = clampLayoutSize(child, std::max(0, contentWidth - child.computedStyle().margin[1] - child.computedStyle().margin[3]), true);
					if (child.layout.width != width) {
						child.layout.width = clampLayoutExtent(width);
						engine_.repositionChildren(id);
					}
				}
				// height: stretch fills a definite container height less the
				// margins (CSS Sizing 4, 5.1.1); an indefinite one leaves it auto.
				if (child.computedStyle().height_expression == kSizeStretch && hasExplicitHeight(node_)) {
					const int height = clampLayoutSize(child, std::max(0, contentHeight - child.computedStyle().margin[0] - child.computedStyle().margin[2]), false);
					if (child.layout.height != height) {
						child.layout.height = clampLayoutExtent(height);
						engine_.repositionChildren(id);
					}
				}
				const int slack = contentWidth - child.layout.width - child.computedStyle().margin[1] - child.computedStyle().margin[3];
				child.layout.x = boxInset(node_.computedStyle(), 3) + child.computedStyle().margin[3] + blockInlineOffset(child, slack);
			}
		}
		const bool mergeTop = collapsesWithChildren(id_, false);
		const bool mergeBottom = collapsesWithChildren(id_, true);
		int cursor = 0;
		// The exact flow position minus cursor. Percentage heights are
		// fractional; each such box ends on the pixel nearest its exact bottom
		// edge, as browsers snap, so 75% and 25% of 70px are 53 and 17.
		double drift = 0;
		bool first = true;
		CollapsedMargin pending;
		for (int i = 0; i < count; ++i) {
			const int id = children[i];
			Node &child = nodes_[id];
			if (collapsesThrough(id)) {
				// CSS 2.2 8.3.1: an empty box sharing the parent's top margin
				// starts at that edge. Otherwise position it as if it had a bottom
				// border, before its own bottom and following siblings' margins
				// join the group. Its position does not advance normal flow.
				auto before = pending;
				before.add(childEdgeMargin(id_, id, false, true));
				(vertical ? child.layout.x : child.layout.y) = boxInset(node_.computedStyle(), blockMarginSide(false)) + cursor + (first && mergeTop ? 0 : before.value());
				pending.add(childEdgeMargin(id_, id, false));
				continue;
			}
			pending.add(childEdgeMargin(id_, id, false));
			cursor += first && mergeTop ? 0 : pending.value();
			(vertical ? child.layout.x : child.layout.y) = boxInset(node_.computedStyle(), blockMarginSide(false)) + cursor;
			if (const double exact = vertical ? -1 : exactPercentHeight(child, contentHeight); exact >= 0) {
				const double bottom = cursor + drift + exact;
				const int height = static_cast<int>(std::floor(bottom + 0.5)) - cursor;
				if (height >= 0 && height != child.layout.height) {
#if GEA_CSS_SCROLLING
					if (child.layout.scroll_content_height == child.layout.height) child.layout.scroll_content_height = clampInt16(height);
#endif
					child.layout.height = clampLayoutExtent(height);
					engine_.repositionChildren(id);
				}
				drift = bottom - cursor - child.layout.height;
			}
			cursor += vertical ? child.layout.width : child.layout.height;
			pending = childEdgeMargin(id_, id, true);
			first = false;
		}
		cursor += mergeBottom || (first && mergeTop) ? 0 : pending.value();
		if (vertical) {
			if (autosize && !hasExplicitWidth(node_) && !(scrollsOverflowX(node_.computedStyle()) && node_.layout.width > 0))
				node_.layout.width = clampLayoutSize(node_, std::max(0, cursor) + boxInsets(node_.computedStyle(), true), true);
			if (gridAxisReversed(node_, true)) for (int i = 0; i < count; ++i) {
				Node &child = nodes_[children[i]];
				child.layout.x = node_.layout.width - child.layout.x - child.layout.width;
			}
		} else if (autosize && !hasExplicitHeight(node_) && !(scrollsOverflowY(node_.computedStyle()) && node_.layout.height > 0)) {
			node_.layout.height = clampLayoutSize(node_, std::max(0, cursor) + boxInsets(node_.computedStyle(), false), false);
		}
		return true;
	}

	bool layoutFloatChildren(int *children, int count, int contentWidth, int contentHeight, bool autosize)
	{
		if (node_.computedStyle().display != kDisplayBlock) return false;
		bool blocks = false, inlines = false;
		for (int i = 0; i < count; ++i) {
			if (blockBox(nodes_[children[i]])) blocks = true;
			else if (!nodes_[children[i]].computedStyle().float_side) inlines = true;
		}
		if (!splitInlineChildren_ && !(blocks && inlines) && !splitDecoratedInline(nodes_, id_)
#if GEA_CSS_FLOATS
		    && (!subtreeHasFloat(id_) || hoistsFloats())
#endif
		) return false;
		FloatContext context;
		// A parent that assigns this box's width never reads the measured one.
		const bool measureWidth = autosize && !assignedWidth_ && !hasExplicitWidth(node_) &&
		    (node_.parent >= 0 || node_.computedStyle().float_side || intrinsicWidthConstraint(node_)) &&
		    !(scrollsOverflowX(node_.computedStyle()) && node_.layout.width > 0 && !intrinsicWidthConstraint(node_));
		layoutFloatChildrenInContext(children, count, contentWidth, contentHeight, autosize, context, 0, 0, measureWidth);
		if (measureWidth && paddedWidth() != contentWidth) {
			// As in ordinary block layout, measure first, then assign the used
			// containing width. Descendants in an existing float context already
			// have an assigned width and must not shrink it during placement.
			context = {};
			layoutFloatChildrenInContext(children, count, paddedWidth(), contentHeight, autosize, context, 0, 0);
		}
		floatContext_ = nullptr;
		return true;
	}

	void layoutFloatChildrenInContext(int *children, int count, int contentWidth, int contentHeight, bool autosize,
	                                 FloatContext &context, int originX, int originY, bool measureWidth = false)
	{
		floatContext_ = &context;
		auto &floats = context.boxes;
		int flowY = 0;
		int intrinsicWidth = 0;
		CollapsedMargin pending;
		bool first = true, clearedThrough = false;
		// A split decorated inline (splitDecoratedInline): the runs between its
		// blocks become fragments, which reach past its content box on their
		// open sides. outer[] is margin, border and padding per side.
		const bool split = splitDecoratedInline(nodes_, id_);
		const bool rtl = rightToLeft(node_);
		int outer[4];
		for (int s = 0; s < 4; ++s) outer[s] = split ? node_.computedStyle().margin[s] + boxInset(node_.computedStyle(), s) : 0;
		std::vector<InlinePart> parts;
		int partTop = -1, partWidth = 0, trimLeft = 0, trimRight = 0;
		auto blockFollows = [&](int from) {
			for (int k = from; k < count; ++k)
				if (blockBox(nodes_[children[k]]) && !nodes_[children[k]].computedStyle().float_side) return true;
			return false;
		};
		// The inline's start (end) side decorated by margin, border or padding:
		// its first (last) line box is not empty even without content (CSS 2.2
		// 9.4.2), so a fragment holding only that side keeps the strut.
		auto decoratedSide = [&](bool end) {
			const auto &s = node_.computedStyle();
			const int side = (end != rtl) ? 1 : 3;
			return s.margin[side] || boxInset(s, side);
		};
		auto strutHeight = [&]() {
			const auto strut = TextRenderer::inlineFontMetrics(node_.computedStyle());
			return std::max(0, strut.strutAscent + strut.strutDescent);
		};
		bool afterBlock = false;
		auto openEmptyPart = [&](bool firstPart, bool lastPart) {
			flowY += pending.value();
			pending = {};
			if (!firstPart) flowY += outer[0];
			partTop = flowY;
			trimLeft = (rtl ? !lastPart : !firstPart) ? outer[3] : 0;
			trimRight = (rtl ? !firstPart : !lastPart) ? outer[1] : 0;
			partWidth = 0;
			flowY += strutHeight();
		};
		auto closePart = [&]() {
			const int left = rtl ? contentWidth + trimRight - partWidth - (trimLeft ? 0 : boxInset(node_.computedStyle(), 3)) : -trimLeft - (trimLeft ? 0 : boxInset(node_.computedStyle(), 3));
			const int right = rtl ? contentWidth + trimRight + (trimRight ? 0 : boxInset(node_.computedStyle(), 1)) : -trimLeft + partWidth + (trimRight ? 0 : boxInset(node_.computedStyle(), 1));
			const int top = partTop - boxInset(node_.computedStyle(), 0), bottom = flowY + boxInset(node_.computedStyle(), 2);
			InlinePart part;
			part.x = clampInt16(boxInset(node_.computedStyle(), 3) + left);
			part.y = clampInt16(boxInset(node_.computedStyle(), 0) + top);
			part.width = clampInt16(right - left);
			part.height = clampInt16(bottom - top);
			part.sides = static_cast<std::uint8_t>(5 | (trimRight ? 0 : 2) | (trimLeft ? 0 : 8));
			parts.push_back(part);
			partTop = -1;
			partWidth = 0;
		};
		for (int i = 0; i < count; ++i) {
			Node &child = nodes_[children[i]];
			if (!blockBox(child) && !child.computedStyle().float_side) {
				afterBlock = false;
				int end = i + 1;
				// Keep a BR with the line it terminates, then recompute the
				// float exclusions for the next line.
				while (!isLineBreak(nodes_[children[end - 1]]) &&
				       end < count && !blockBox(nodes_[children[end]]) && !nodes_[children[end]].computedStyle().float_side) ++end;
				flowY += pending.value();
				pending = {};
				if (split && partTop < 0) {
					const bool firstPart = parts.empty(), lastPart = !blockFollows(end);
					if (!firstPart) flowY += outer[0];
					partTop = flowY;
					trimLeft = (rtl ? !lastPart : !firstPart) ? outer[3] : 0;
					trimRight = (rtl ? !firstPart : !lastPart) ? outer[1] : 0;
				}
				const int runWidth = contentWidth + (split ? trimLeft + trimRight : 0);
				const int runShift = split ? trimLeft : 0;
				ScratchFrame inlineScratch;
					if (inlineScratch.valid()) {
						auto layoutRun = [&](int width) {
							FlexLayoutPass line(engine_, node_, children + i, end - i, true, width, width, contentHeight, inlineScratch.lines(), true);
							line.measureChildren();
							return line.layoutInlineFlow(false, true);
						};
#if GEA_CSS_FIRST_LINE
						NodeRareData *ownerRare = rareDataFor(id_);
						const bool ownerLineWasValid = ownerRare && ownerRare->firstLineBackground.lineValid;
#endif
					// The floats at the line's top narrow the run before its first
					// layout; a taller first line that meets more of them, or a move
					// down past them, lays the run out again at the final width.
					auto exclusions = [&](int lineHeight, int &left, int &right, int &nextBottom) {
						left = 0; right = runWidth; nextBottom = INT_MAX;
						for (const auto &f : floats) {
							if (originY + flowY >= f.bottom || originY + flowY + lineHeight <= f.top) continue;
							if (f.side == 1) left = std::max(left, f.right - originX + runShift);
							else right = std::min(right, f.left - originX + runShift);
							nextBottom = std::min(nextBottom, f.bottom - originY);
						}
					};
					int left = 0, right = runWidth, nextBottom = INT_MAX;
					exclusions(1, left, right, nextBottom);
					int laidOut = std::max(0, right - left);
					auto extent = layoutRun(laidOut);
					// If even the first unbreakable unit cannot fit beside a float,
					// move this line down to the next float boundary and retry.
					// Once the whole containing width is available, the word may overflow.
					int minimum = 0;
					for (int j = i; j < end && minimum == 0; ++j) {
						const Node &item = nodes_[children[j]];
						if (isLineBreak(item)) break;
						const int inner = FlexLayoutPass::transparentInlineRun(item);
						minimum = item.type == NodeType::Text || inner >= 0
						    ? TextRenderer::firstUnbreakableWidth(inner >= 0 ? nodes_[inner] : item)
						    : item.layout.width;
						minimum += item.computedStyle().margin[1] + item.computedStyle().margin[3];
						if (item.type == NodeType::Text) minimum += boxInsets(item.computedStyle(), true);
					}
					for (;;) {
						exclusions(extent.firstLineHeight, left, right, nextBottom);
						if (minimum <= right-left || (left == 0 && right == runWidth) || nextBottom == INT_MAX) break;
						flowY = nextBottom;
					}
					if (std::max(0, right - left) != laidOut) extent = layoutRun(std::max(0, right - left));
					// A float after a one-line run goes to the top of that line when it
					// fits beside the run's content (CSS 2.2 9.5.1): place the float
					// first, then flow the run again beside it.
					if (end < count && nodes_[children[end]].computedStyle().float_side && !nodes_[children[end]].computedStyle().clear_side &&
					    !isLineBreak(nodes_[children[end - 1]]) && extent.height == extent.firstLineHeight) {
						const Node &next = nodes_[children[end]];
						engine_.layoutNode(children[end], contentWidth, contentHeight, measureWidth);
						if (extent.width + next.layout.width + next.computedStyle().margin[1] + next.computedStyle().margin[3] <= right - left) {
#if GEA_CSS_FIRST_LINE
							if (ownerRare) ownerRare->firstLineBackground.lineValid = ownerLineWasValid;
#endif
							std::rotate(children + i, children + end, children + end + 1);
							--i;
							continue;
						}
					}
#if GEA_CSS_FIRST_LINE
					if (!ownerLineWasValid && ownerRare && ownerRare->firstLineBackground.lineValid)
						ownerRare->firstLineBackground.lineY = clampInt16(ownerRare->firstLineBackground.lineY + flowY);
					for (int j = i; j < end; ++j) {
						const int childId = children[j];
						const int runId = FlexLayoutPass::transparentInlineRun(nodes_[childId]);
						for (int fragmentId : {childId, runId}) {
							if (fragmentId < 0) continue;
							if (NodeRareData *rare = rareDataFor(fragmentId)) {
								auto &fragment = rare->firstLineFragment;
								if (fragment.valid && fragment.contextNode == id_) {
									fragment.x = clampInt16(fragment.x + left - runShift);
									fragment.y = clampInt16(fragment.y + flowY);
								}
							}
						}
					}
#endif
					for (int j = i; j < end; ++j) {
						nodes_[children[j]].layout.x += left - runShift;
						nodes_[children[j]].layout.y += flowY;
					}
					// A fragment whose untrimmed side has margin, border or padding
					// is not an empty line box (CSS 2.2 9.4.2): it keeps the
					// inline's strut even when its runs are collapsed whitespace.
					if (split && extent.height == 0) {
						const bool startOpen = rtl ? trimRight : trimLeft, endOpen = rtl ? trimLeft : trimRight;
						if ((!startOpen && decoratedSide(false)) || (!endOpen && decoratedSide(true))) extent.height = strutHeight();
					}
					flowY += extent.height;
					// Floats beside the run add their width to the max-content size.
					intrinsicWidth = std::max(intrinsicWidth, left + extent.width + runWidth - right);
					if (split) {
						// A one-line run's collapsible trailing space hangs past the fragment.
						const int lastItem = children[isLineBreak(nodes_[children[end - 1]]) && end - 1 > i ? end - 2 : end - 1];
						const int hang = extent.height == extent.firstLineHeight ? FlexLayoutPass::hangingSpace(nodes_[lastItem]) : 0;
						partWidth = std::max(partWidth, left + extent.width - hang);
					}
					const Node &last = nodes_[children[end - 1]];
					if (isLineBreak(last)) for (const auto &f : floats)
						if (last.computedStyle().clear_side & f.side) flowY = std::max(flowY, f.bottom - originY);
				}
				first = false; clearedThrough = false;
				i = end - 1;
				continue;
			}
			const bool splitBlock = split && !child.computedStyle().float_side && blockBox(child);
			if (splitBlock && partTop < 0 && parts.empty() && !afterBlock && decoratedSide(false)) openEmptyPart(true, false);
			if (splitBlock) afterBlock = true;
			if (splitBlock && partTop >= 0) {
				closePart();
				flowY += outer[2];
			}
			// A block splitting an inline fills the parent's content box.
			const int area = splitBlock ? contentWidth + outer[1] + outer[3] : contentWidth;
			const bool block = !child.computedStyle().float_side && blockBox(child);
			const bool automaticWidth = block && !hasExplicitWidth(child) && !isIntrinsicSizeExpression(child.computedStyle().width_expression) &&
			    writingMode(child) == 0 && !(preferredRatio(child) > 0 && hasExplicitHeight(child)) && tableRole(child.computedStyle()) != kTableRoleTable;
			gAssignedWidth = automaticWidth && !measureWidth;
			engine_.layoutNode(children[i], area, contentHeight, measureWidth);
			const int measuredOuterW = child.layout.width + child.computedStyle().margin[3] + child.computedStyle().margin[1];
			// Ordinary blocks still fill their containing block beside floats;
			// only their line boxes are shortened by float exclusions.
			if (automaticWidth) {
				const int width = clampLayoutSize(child, std::max(0, area - child.computedStyle().margin[1] - child.computedStyle().margin[3]), true);
				if (child.layout.width != width) {
					child.layout.width = clampLayoutExtent(width);
					engine_.repositionChildren(children[i]);
				}
			}
			int outerW = child.layout.width + child.computedStyle().margin[3] + child.computedStyle().margin[1];
			int outerH = child.layout.height + child.computedStyle().margin[0] + child.computedStyle().margin[2];
			const bool mergeTop = first && collapsesWithChildren(id_, false);
			if (!block && !child.computedStyle().float_side) {
				flowY += mergeTop ? 0 : pending.value();
				pending = {};
				first = false;
			}
			// A wrapper whose hypothetical top a block formatting context settles,
			// with floats placed at that top before it, first tries that context
			// before its own margin, the floats beside it. When they push it down,
			// its margin is dropped like clearance and the wrapper keeps the top
			// without it; when it fits there, the margin adjoins after all.
			const int outerCandidate = context.pushCandidate;
			int candidate = -1;
			if (block && !establishesBlockContext(child) && child.first_child >= 0 && collapsesWithChildren(children[i], false)) {
				bool chainFloats = false;
				const int resolver = marginChainResolver(children[i], chainFloats);
				if (resolver >= 0 && chainFloats && !context.hasClearance(resolver)) {
					candidate = resolver;
					context.cleared.push_back(resolver);
					context.pushCandidate = resolver;
				}
			}
			const bool pushCandidate = block && children[i] == context.pushCandidate;
			auto before = pending;
			if (block) before.add(childEdgeMargin(id_, children[i], false, true));
			// Normal blocks clear their border edge, after adjoining margins
			// collapse. Floats instead clear their outer edge (CSS 2.2 9.5.2).
			int y = pushCandidate ? flowY : block ? flowY + (mergeTop ? 0 : before.value()) :
			    child.computedStyle().float_side ? std::max(flowY + (mergeTop ? 0 : pending.value()), context.lastTop - originY) : flowY;
			const int hypotheticalY = y;
			int clearBottom = INT_MIN;
			for (const auto &f : floats)
				if (child.computedStyle().clear_side & f.side) clearBottom = std::max(clearBottom, f.bottom - originY);
			const bool clearance = block && !pushCandidate && clearBottom != INT_MIN && (clearBottom > hypotheticalY || context.hasClearance(children[i]));
			// Once clearance separated the margins, rebasing the wrapper must
			// not mistake the now non-collapsing margin for a new hypothetical
			// position. CSS permits aligning exactly to the float bottom, even
			// when that requires negative clearance above the top margin.
			y = clearance ? clearBottom : std::max(y, clearBottom);
			if (clearance && !context.hasClearance(children[i])) context.cleared.push_back(children[i]);
			int left = 0, right = area, contextX = 0, contextFree = 0;
			const bool independentBlock = block && establishesBlockContext(child);
			if (child.computedStyle().float_side || child.computedStyle().display != kDisplayBlock || establishesBlockContext(child)) {
				// An automatic-width BFC tries the widest opportunity at each y
				// first and narrows only while its height meets more floats. Its
				// width never grows back, so a height that depends on the width
				// (aspect-ratio, wrapping) cannot make this search oscillate. An
				// automatic-width table shrinks to fit the opportunity on its own.
				const bool autoTable = independentBlock && !hasExplicitWidth(child) && tableRole(child.computedStyle()) == kTableRoleTable;
				const bool searchWidth = independentBlock && (automaticWidth || autoTable);
				int extent = searchWidth ? 1 : independentBlock ? int(child.layout.height) : outerH;
				int tableConstraint = -1;
				for (;;) {
					left = 0; right = area;
					int nextY = 32767;
					bool hasLeft = false, hasRight = false;
					for (const auto &global : floats) {
						// A float without area excludes nothing from a formatting context.
						if (independentBlock && (global.right <= global.left || global.bottom <= global.top)) continue;
						const FloatBox f{global.left - originX, global.top - originY, global.right - originX, global.bottom - originY, global.side};
						if (y >= f.bottom || y + std::max(1, extent) <= f.top) continue;
						if (f.side == 1) { left = std::max(left, f.right); hasLeft = true; }
						else { right = std::min(right, f.left); hasRight = true; }
						nextY = std::min(nextY, f.bottom);
					}
					bool fits = outerW <= right - left;
					if (independentBlock) {
						// A BFC's border box cannot overlap float margin boxes.
						// Automatic width uses the remaining interval. Beside a
						// float, a negative margin counts as zero on both sides.
						const bool beside = hasLeft || hasRight;
						const int marginStart = beside ? std::max<int>(0, child.computedStyle().margin[3]) : child.computedStyle().margin[3];
						const int marginEnd = beside ? std::max<int>(0, child.computedStyle().margin[1]) : child.computedStyle().margin[1];
						const int start = hasLeft ? std::max(marginStart, left) : marginStart;
						const int end = hasRight ? std::min(area - marginEnd, right) : area - marginEnd;
						contextX = start - child.computedStyle().margin[3];
						if (searchWidth && end >= start) {
							const int width = clampLayoutSize(child, end - start, true);
							if (autoTable ? tableConstraint != width : child.layout.width != width) {
								gAssignedWidth = !autoTable;
								engine_.layoutNode(children[i], width + child.computedStyle().margin[1] + child.computedStyle().margin[3], contentHeight);
								if (!autoTable) {
									child.layout.width = clampLayoutExtent(width);
									engine_.repositionChildren(children[i]);
								}
								tableConstraint = width;
								outerW = child.layout.width + child.computedStyle().margin[1] + child.computedStyle().margin[3];
								outerH = child.layout.height + child.computedStyle().margin[0] + child.computedStyle().margin[2];
							}
							if (child.layout.height > extent) { extent = child.layout.height; continue; }
						}
						fits = child.layout.width <= end - start;
						contextFree = end - start - child.layout.width;
					}
					if (fits || nextY == 32767) break;
					y = nextY;
					if (searchWidth) extent = 1;
				}
				if (pushCandidate && y != hypotheticalY) context.pushedCandidate = children[i];
			}
			// A normal block ignores floats; auto margins center it, and in
			// right-to-left flow one that does not fill the line hugs the right.
			// A block formatting context beside floats centers with auto margins in
			// the space between them.
			const int selfJustify = (GEA_CSS_JUSTIFY_SELF ? rstyle(child.computedStyle()).justify_self : -1);
			const bool autoMargins = (child.computedStyle().margin_auto & 10) || (selfJustify >= 0 ? selfJustify : node_.computedStyle().justify_items) > 0;
			const int x = (block && !independentBlock ? left + blockInlineOffset(child, right - left - outerW) :
			               child.computedStyle().float_side == 2 ? right - outerW :
			               independentBlock ? contextX + (autoMargins ? blockInlineOffset(child, contextFree) : 0) : left) -
			    (splitBlock ? outer[3] : 0);
			intrinsicWidth = std::max(intrinsicWidth, child.computedStyle().float_side
			    ? left + outerW + contentWidth - right : measuredOuterW);
			child.layout.x = boxInset(node_.computedStyle(), 3) + x + child.computedStyle().margin[3];
			child.layout.y = boxInset(node_.computedStyle(), 0) + y + (block ? 0 : child.computedStyle().margin[0]);
			if (block && !establishesBlockContext(child) && child.first_child >= 0) {
				LayoutNodePass nested(engine_, children[i], area, contentHeight);
				// A block of inline content keeps its own row layout unless a float
				// reaches its top: then its lines are placed here, shortened by the
				// floats beside them (CSS 2.2 9.5).
				bool floatsReach = false;
				for (const auto &f : floats)
					if (f.bottom > originY + y) { floatsReach = true; break; }
				if (floatsReach || !nested.resolveInlineFormattingRow()) {
					ScratchFrame nestedScratch;
					if (nestedScratch.valid()) {
						const int nestedCount = nested.collectFormattingChildren(nestedScratch.children(), kMaxChildren);
						const auto precedingFloats = floats.size();
						const int precedingTop = context.lastTop;
						auto placeDescendants = [&]() {
							nested.layoutFloatChildrenInContext(nestedScratch.children(), nestedCount, nested.paddedWidth(), nested.paddedHeight(), true,
							    context, originX + x + child.computedStyle().margin[3] + boxInset(child.computedStyle(), 3), originY + y + boxInset(child.computedStyle(), 0));
						};
						placeDescendants();
						if (candidate >= 0 && context.pushedCandidate != candidate) {
							context.uncleared(candidate);
							context.pushCandidate = outerCandidate;
							candidate = -1;
						}
						// Actual descendant clearance can separate a margin that was
						// adjoining this wrapper's top during hypothetical placement.
						// Rebase the subtree with that separation recorded; discard
						// its provisional floats before placing them at the final edge.
						auto separated = pending;
						separated.add(childEdgeMargin(id_, children[i], false, true));
						int finalY = flowY + (first && collapsesWithChildren(id_, false) ? 0 : separated.value());
						if (clearance) finalY = clearBottom;
						for (std::size_t f = 0; f < precedingFloats; ++f)
							if (child.computedStyle().clear_side & floats[f].side) finalY = std::max(finalY, floats[f].bottom - originY);
						if (finalY != y) {
							y = finalY;
							child.layout.y = boxInset(node_.computedStyle(), 0) + y;
							floats.resize(precedingFloats);
							context.lastTop = precedingTop;
							placeDescendants();
						}
						nested.updateScrollContentSize();
						nested.positionAbsoluteChildren();
						nested.applyRelativeOffsets();
						// This result depends on preceding floats, beyond the size-only memo key.
						engine_.invalidateMemo(children[i]);
					}
				}
			}
			if (candidate >= 0 && context.pushedCandidate != candidate) context.uncleared(candidate);
			context.pushCandidate = outerCandidate;
			if (child.computedStyle().float_side) {
				floats.push_back({originX + x, originY + y, originX + x + outerW, originY + y + outerH, child.computedStyle().float_side});
				context.lastTop = originY + y;
			} else if (block && collapsesThrough(children[i])) {
				if (clearance) {
					// The cleared empty box's margins can still collapse forward,
					// but that group cannot escape through the parent's bottom.
					flowY = y - childEdgeMargin(id_, children[i], false, true).value();
					pending = {};
					first = false;
					clearedThrough = true;
				}
				pending.add(childEdgeMargin(id_, children[i], false));
			} else if (block) {
				flowY = y + child.layout.height;
				pending = childEdgeMargin(id_, children[i], true);
				first = false;
				clearedThrough = false;
			} else flowY = y + outerH;
		}
		if (split && afterBlock && partTop < 0 && decoratedSide(true)) openEmptyPart(parts.empty(), true);
		if (partTop >= 0) closePart();
		if (split) ensureRareData(id_).inlineParts = std::move(parts);
		// A float hoisted out of an inline box (collectFormattingChildren) was
		// placed in this box's coordinates; store it relative to its parent.
		for (int i = 0; i < count; ++i) {
			Node &child = nodes_[children[i]];
			if (!child.computedStyle().float_side || child.parent == id_) continue;
			for (int p = child.parent; p >= 0 && p != id_; p = nodes_[p].parent) {
				child.layout.x -= nodes_[p].layout.x;
				child.layout.y -= nodes_[p].layout.y;
			}
		}
		if (clearedThrough || (!collapsesWithChildren(id_, true) && !(first && collapsesWithChildren(id_, false))))
			flowY += pending.value();
		if (measureWidth)
			node_.layout.width = clampLayoutExtent(clampLayoutSize(node_, intrinsicWidth + boxInsets(node_.computedStyle(), true), true));
		if (autosize && !hasExplicitHeight(node_)) {
			// Float enclosure is finalized with all same-context descendants.
			node_.layout.height = clampBorderSize(engine_, node_, flowY + boxInsets(node_.computedStyle(), false), false);
		}
	}

	// Direction for FlexLayoutPass. Explicit flex-direction / display:flex win
	// (usesRowLayout). Otherwise a plain block whose in-flow children are all
	// inline-level flows them on a row (CSS inline formatting); a block with any
	// block-level in-flow child stacks them (column), as a browser would.
	bool resolveRowDirection() const
	{
		if (node_.computedStyle().display == kDisplayFlex)
			return flexRowDirection(node_.computedStyle()) != (writingMode(node_) != 0);
		return resolveInlineFormattingRow();
	}

	// True when the row direction is SYNTHESIZED from inline-level children —
	// gea's stand-in for an inline formatting context — rather than declared by
	// display:flex / flex-direction. Such a row behaves like a run of line boxes
	// (wraps, never flex-shrinks, aligns on the shared baseline), which is what
	// FlexLayoutPass's `inlineRow` flag switches on.
	bool resolveInlineFormattingRow() const
	{
		if (usesRowLayout(node_.computedStyle())) return false;
		if (node_.computedStyle().flex_direction_explicit || node_.computedStyle().display != kDisplayBlock) return false;
		bool anyInFlow = false, allInline = true;
		visitFormattingChildren(nodes_, id_, [&](int c) {
			const Node &child = nodes_[c];
			if (child.computedStyle().display == kDisplayNone || isOutOfFlowPosition(child.computedStyle().position)) return;
			if (suppressAnonymousWhitespace(nodes_, child.parent, c)) return;
			if (!LayoutEngine::isInlineLevelNode(child)) allInline = false;
			anyInFlow = true;
		});
		return anyInFlow && allInline;
	}

	void measureGridChildren(int *children, int childCount, int padWidth, int padHeight)
	{
		for (int i = 0; i < childCount; ++i) {
			(void)padHeight;
			engine_.layoutNode(children[i], padWidth, 0);
		}
	}

	void computeTrackSizes(int count,
	                       const int8_t *types,
	                       const int16_t *values,
	                       const int *autoSizes,
	                       int available,
	                       int gap,
	                       int *outSizes)
	{
		int fixedTotal = 0;
		int totalFr = 0;
		for (int i = 0; i < count; ++i) {
			outSizes[i] = 0;
			if (types[i] == 1) {
				outSizes[i] = values[i];
				fixedTotal += outSizes[i];
			} else if (types[i] == 2) {
				totalFr += values[i] > 0 ? values[i] : 1;
			} else {
				outSizes[i] = autoSizes ? autoSizes[i] : 0;
				fixedTotal += outSizes[i];
			}
		}

		const int gapTotal = count > 1 ? (count - 1) * gap : 0;
		int remaining = available - fixedTotal - gapTotal;
		if (remaining < 0) remaining = 0;

		int assignedFr = 0;
		for (int i = 0; i < count; ++i) {
			if (types[i] != 2) continue;
			const int fr = values[i] > 0 ? values[i] : 1;
			int size = totalFr > 0 ? remaining * fr / totalFr : 0;
			outSizes[i] = size;
			assignedFr += size;
		}
		if (totalFr > 0 && assignedFr < remaining) {
			for (int i = count - 1; i >= 0; --i) {
				if (types[i] == 2) {
					outSizes[i] += remaining - assignedFr;
					break;
				}
			}
		}
	}

	int gridTrackTotalSize(int count, const int *sizes, int gap) const
	{
		int total = 0;
		for (int i = 0; i < count; ++i) total += sizes[i] + (i > 0 ? gap : 0);
		return total;
	}

	void stretchAutoGridTracks(int count, const int8_t *types, int *sizes,
	                           int available, int gap, int alignment) const
	{
		// CSS Grid track sizing, "Stretch auto Tracks": normal/stretch
		// distributes remaining space equally to auto tracks, not to items.
		if (alignment != 0) return;
		int free = available - gridTrackTotalSize(count, sizes, gap);
		int autoCount = 0;
		for (int i = 0; i < count; ++i) if (types[i] == 0) ++autoCount;
		if (free <= 0 || !autoCount) return;
		for (int i = 0; i < count; ++i) {
			if (types[i] != 0) continue;
			const int extra = free / autoCount;
			sizes[i] += extra;
			free -= extra;
			--autoCount;
		}
	}

	int gridContentOffset(int available, int total, int alignment, int index, int count) const
	{
		int free = available - total;
		if (isDistributedAlignment(alignment)) return distributedAlignmentOffset(alignment, free, index, count);
		alignment = usedAlignment(alignment, free);
		if (free < 0 && alignment != 1 && alignment != 2) free = 0;
		if (alignment == 1) return free / 2;
		if (alignment == 2) return free;
		return 0;
	}

	void stretchGridChild(int child, Node &childNode, int cellWidth, int cellHeight, int alignX, int alignY)
	{
		bool resized = false;
		const int availableWidth = cellWidth - childNode.computedStyle().margin[1] - childNode.computedStyle().margin[3];
		const int availableHeight = cellHeight - childNode.computedStyle().margin[0] - childNode.computedStyle().margin[2];
		const int width = clampLayoutSize(childNode, availableWidth < 0 ? 0 : availableWidth, true);
		const int height = clampLayoutSize(childNode, availableHeight < 0 ? 0 : availableHeight, false);
		if (alignX == 0 && !(childNode.computedStyle().margin_auto & 10) && !hasExplicitWidth(childNode) && !isIntrinsicSizeExpression(childNode.computedStyle().width_expression) && childNode.layout.width != width) {
			childNode.layout.width = width;
			resized = true;
		}
		if (alignY == 0 && !(childNode.computedStyle().margin_auto & 5) && !hasExplicitHeight(childNode) && !isIntrinsicSizeExpression(childNode.computedStyle().height_expression) && childNode.layout.height != height) {
			childNode.layout.height = height;
			resized = true;
		}
		if (resized) engine_.repositionChildren(child);
	}

	// One axis of the explicit grid, with any automatic repeat expanded.
	struct GridTemplateAxis {
		int count = 0;
		int8_t types[kMaxGridLayoutTracks] = {};
		int16_t values[kMaxGridLayoutTracks] = {};
		int repeatStart = 0, repeatEnd = 0;  // the repeated tracks
		bool fit = false;                    // auto-fit: empty ones collapse
	};

	// repeat(auto-fill | auto-fit, ...) repeats its fixed tracks as often as
	// they fit a definite size of the container, at least once (CSS Grid
	// 7.2.3.2); a size that is not definite takes one repetition.
	GridTemplateAxis gridTemplateAxis(bool columns, int padWidth, int padHeight) const
	{
		GridTemplateAxis axis;
		const RareStyle &rs = rstyle(node_.computedStyle());
		const int stored = std::min<int>(columns ? rs.grid_column_count : rs.grid_row_count, kMaxGridTracks);
		const int8_t *types = columns ? rs.grid_column_type : rs.grid_row_type;
		const int16_t *values = columns ? rs.grid_column_value : rs.grid_row_value;
		const int repeat = columns ? rs.grid_column_repeat : rs.grid_row_repeat;
		const int start = (repeat >> 3) & 7, length = (repeat & 7) + 1;
		int times = 1;
		if (repeat & 0x80) {
			const ComputedStyle &style = node_.computedStyle();
			const bool definite = writingMode(node_) == 0 && (columns
			    ? hasExplicitWidth(node_) || (intrinsicWidthConstraint(node_) == 0 && !isAtomicInline(style) && !style.float_side &&
			                                  !isOutOfFlowPosition(style.position))
			    : hasExplicitHeight(node_));
			if (definite) {
				const int available = columns ? padWidth : padHeight;
				const int gap = resolvedGap(node_, !columns, padWidth, padHeight);
				int others = 0, repeated = 0;
				for (int t = 0; t < stored; ++t) (t >= start && t < start + length ? repeated : others) += types[t] == 1 ? values[t] : 0;
				const int otherTracks = stored - length;
				auto total = [&](int n) { return others + n * repeated + gap * std::max(0, otherTracks + n * length - 1); };
				while (otherTracks + (times + 1) * length <= kMaxGridLayoutTracks && total(times + 1) <= available) ++times;
			}
			axis.repeatStart = start;
			axis.repeatEnd = start + times * length;
			axis.fit = (repeat & 0x40) != 0;
		}
		for (int t = 0; t < stored && axis.count < kMaxGridLayoutTracks; ++t) {
			const bool repeated = (repeat & 0x80) && t >= start && t < start + length;
			if (repeated && t != start) continue;
			for (int n = 0; n < (repeated ? times : 1); ++n)
				for (int k = 0; k < (repeated ? length : 1) && axis.count < kMaxGridLayoutTracks; ++k) {
					axis.types[axis.count] = types[t + k];
					axis.values[axis.count] = values[t + k];
					++axis.count;
				}
		}
		return axis;
	}

	void layoutGridChildren(int *children, int childCount, int padWidth, int padHeight, bool allowAutosizeParent)
	{
#if GEA_CSS_GRID
		const bool vertical = writingMode(node_) != 0;
		const GridTemplateAxis columnTemplate = gridTemplateAxis(true, padWidth, padHeight);
		const GridTemplateAxis rowTemplate = gridTemplateAxis(false, padWidth, padHeight);
		if (!childCount && !columnTemplate.count && !rowTemplate.count) {
			if (auto *rare = rareDataFor(id_)) rare->gridLayout.reset();
			if (allowAutosizeParent) autosizeEmptyNode();
			return;
		}
		int columnCount = std::max(childCount ? 1 : 0, columnTemplate.count);
		int rowCount = std::max(childCount ? 1 : 0, rowTemplate.count);
		// shim: how far below its row's shared baseline the item's own lies.
		struct Placement { GridAxisPlacement column, row; int shim = 0; };
		std::vector<Placement> placements(childCount);
		int columnOrigin = 0, rowOrigin = 0;
		for (int i = 0; i < childCount; ++i) {
			const auto &rs = rstyle(nodes_[children[i]].computedStyle());
			auto &p = placements[i];
			p.column = gridAxisPlacement(rs.grid_line[1], rs.grid_line[3], columnTemplate.count, false);
			p.row = gridAxisPlacement(rs.grid_line[0], rs.grid_line[2], rowTemplate.count, false);
			if (p.column.start != kUnset) columnOrigin = std::max(columnOrigin, -p.column.start);
			if (p.row.start != kUnset) rowOrigin = std::max(rowOrigin, -p.row.start);
			columnCount = std::max(columnCount, p.column.end == kUnset ? p.column.span : p.column.end);
			if (p.row.end != kUnset) rowCount = std::max(rowCount, p.row.end);
		}
		columnOrigin = std::min(columnOrigin, kMaxGridLayoutTracks - 1);
		rowOrigin = std::min(rowOrigin, kMaxGridLayoutTracks - 1);
		columnCount = std::min(kMaxGridLayoutTracks, columnCount + columnOrigin);
		rowCount = std::min(kMaxGridLayoutTracks, rowCount + rowOrigin);
		uint64_t occupied[kMaxGridLayoutTracks][2] = {};
		auto fits = [&](int row, int column, int rows, int columns) {
			if (row + rows > kMaxGridLayoutTracks || column + columns > kMaxGridLayoutTracks) return false;
			for (int y = row; y < row + rows; ++y)
				for (int x = column; x < column + columns; ++x)
					if (occupied[y][x / 64] & (uint64_t{1} << (x % 64))) return false;
			return true;
		};
		auto occupy = [&](Placement &p) {
			p.row.start = std::clamp(p.row.start, 0, kMaxGridLayoutTracks - p.row.span);
			p.column.start = std::clamp(p.column.start, 0, kMaxGridLayoutTracks - p.column.span);
			p.row.end = p.row.start + p.row.span;
			p.column.end = p.column.start + p.column.span;
			rowCount = std::max(rowCount, p.row.end);
			columnCount = std::max(columnCount, p.column.end);
			for (int y = p.row.start; y < p.row.end; ++y)
				for (int x = p.column.start; x < p.column.end; ++x)
					occupied[y][x / 64] |= uint64_t{1} << (x % 64);
		};
		for (auto &p : placements) {
			if (p.row.start != kUnset) p.row.start = std::clamp(p.row.start + rowOrigin, 0, kMaxGridLayoutTracks - p.row.span);
			if (p.column.start != kUnset) p.column.start = std::clamp(p.column.start + columnOrigin, 0, kMaxGridLayoutTracks - p.column.span);
			if (p.row.start != kUnset && p.column.start != kUnset) occupy(p);
		}
		int rowCursor[kMaxGridLayoutTracks] = {};
		for (auto &p : placements) {
			if (p.row.start == kUnset || p.column.start != kUnset) continue;
			int x = rowCursor[p.row.start];
			while (x + p.column.span < kMaxGridLayoutTracks && !fits(p.row.start, x, p.row.span, p.column.span)) ++x;
			p.column.start = x;
			occupy(p);
			rowCursor[p.row.start] = p.column.end;
		}
		int cursorRow = 0, cursorColumn = 0;
		for (auto &p : placements) {
			if (p.row.start != kUnset) continue;
			if (p.column.start != kUnset) {
				if (p.column.start < cursorColumn) ++cursorRow;
				cursorColumn = p.column.start;
				while (cursorRow + p.row.span < kMaxGridLayoutTracks && !fits(cursorRow, cursorColumn, p.row.span, p.column.span)) ++cursorRow;
			} else {
				while (cursorRow + p.row.span <= kMaxGridLayoutTracks) {
					if (cursorColumn + p.column.span > columnCount) { ++cursorRow; cursorColumn = 0; continue; }
					if (fits(cursorRow, cursorColumn, p.row.span, p.column.span)) break;
					++cursorColumn;
				}
				p.column.start = cursorColumn;
			}
			p.row.start = cursorRow;
			occupy(p);
			cursorColumn = p.column.end;
		}
		// auto-fit collapses the repeated tracks no item occupies (CSS Grid
		// 7.2.3.2): they size to zero.
		bool columnCollapsed[kMaxGridLayoutTracks] = {}, rowCollapsed[kMaxGridLayoutTracks] = {};
		for (bool columns : {true, false}) {
			const GridTemplateAxis &axis = columns ? columnTemplate : rowTemplate;
			if (!axis.fit) continue;
			bool *collapsed = columns ? columnCollapsed : rowCollapsed;
			const int origin = columns ? columnOrigin : rowOrigin;
			for (int t = axis.repeatStart + origin; t < axis.repeatEnd + origin && t < kMaxGridLayoutTracks; ++t) {
				collapsed[t] = true;
				for (const auto &placement : placements) {
					const auto &p = columns ? placement.column : placement.row;
					if (p.start <= t && t < p.end) collapsed[t] = false;
				}
			}
		}
		// CSS Box 4 margin-trim: an item in the first or last row or column has
		// no margin against that edge of the grid, until this pass ends.
		// Collapsed tracks do not count.
		TrimmedMargins trimmed;
		if (const int trim = rstyle(node_.computedStyle()).margin_trim) {
			int firstRow = 0, lastRow = rowCount, firstColumn = 0, lastColumn = columnCount;
			while (firstRow < rowCount && rowCollapsed[firstRow]) ++firstRow;
			while (lastRow > 0 && rowCollapsed[lastRow - 1]) --lastRow;
			while (firstColumn < columnCount && columnCollapsed[firstColumn]) ++firstColumn;
			while (lastColumn > 0 && columnCollapsed[lastColumn - 1]) --lastColumn;
			for (int i = 0; i < childCount; ++i) {
				const auto &p = placements[i];
				const bool atEdge[4] = {p.row.start == firstRow, p.row.end == lastRow, p.column.start == firstColumn, p.column.end == lastColumn};
				for (int flag = 0; flag < 4; ++flag)
					if ((trim & (1 << flag)) && atEdge[flag]) trimmed.cut(children[i], marginTrimSide(node_, flag));
			}
		}

		const int columnGap = resolvedGap(node_, false, padWidth, padHeight);
		const int rowGap = resolvedGap(node_, true, padWidth, padHeight);
		measureGridChildren(children, childCount, padWidth, padHeight);
		// Items aligned by first baseline that start in the same row share that
		// row's baseline (CSS Align 3, 9.1; CSS Grid 1, 10.3): each sits lower by
		// its shim, which also joins its contribution to an auto row. A vertical
		// grid keeps the start fallback of usedGridAlignment. A grid without a
		// baseline item pays one alignment read per item.
		if (!vertical) {
			auto baselineAligned = [&](const Node &child) {
				const int align = child.computedStyle().align_self >= 0 ? child.computedStyle().align_self : node_.computedStyle().align_items;
				return (align & 15) == 5;
			};
			bool any = false;
			for (int i = 0; i < childCount && !any; ++i) any = baselineAligned(nodes_[children[i]]);
			if (any) {
				int rowBaseline[kMaxGridLayoutTracks];
				std::fill(rowBaseline, rowBaseline + rowCount, INT_MIN);
				const FlexLayoutPass probe(engine_, node_, children, childCount, false, padHeight, padWidth, padHeight, nullptr);
				for (int i = 0; i < childCount; ++i) {
					const Node &child = nodes_[children[i]];
					if (!baselineAligned(child)) continue;
					placements[i].shim = child.computedStyle().margin[0] + probe.firstBaseline(child);
					int &row = rowBaseline[placements[i].row.start];
					row = std::max(row, placements[i].shim);
				}
				for (int i = 0; i < childCount; ++i)
					if (baselineAligned(nodes_[children[i]])) placements[i].shim = rowBaseline[placements[i].row.start] - placements[i].shim;
			}
		}

		int8_t columnTypes[kMaxGridLayoutTracks] = {0};
		int8_t rowTypes[kMaxGridLayoutTracks] = {0};
		int16_t columnValues[kMaxGridLayoutTracks] = {0};
		int16_t rowValues[kMaxGridLayoutTracks] = {0};
		for (int i = 0; i < columnCount; ++i) {
			const int track = i - columnOrigin;
			columnTypes[i] = track >= 0 && track < columnTemplate.count ? columnTemplate.types[track] : 0;
			columnValues[i] = track >= 0 && track < columnTemplate.count ? columnTemplate.values[track] : 0;
			if (columnCollapsed[i]) { columnTypes[i] = 1; columnValues[i] = 0; }
		}
		for (int i = 0; i < rowCount; ++i) {
			const int track = i - rowOrigin;
			rowTypes[i] = track >= 0 && track < rowTemplate.count ? rowTemplate.types[track] : 0;
			rowValues[i] = track >= 0 && track < rowTemplate.count ? rowTemplate.values[track] : 0;
			if (rowCollapsed[i]) { rowTypes[i] = 1; rowValues[i] = 0; }
		}

		int autoColumns[kMaxGridLayoutTracks] = {0};
		int autoRows[kMaxGridLayoutTracks] = {0};
		// Resolve increasing span lengths. Contributions with the same span
		// share one set of base sizes and commit their maximum planned growth
		// together, so source order cannot bias overlapping spans.
		for (bool columns : {true, false}) {
			int *sizes = columns ? autoColumns : autoRows;
			const int8_t *types = columns ? columnTypes : rowTypes;
			const int16_t *values = columns ? columnValues : rowValues;
			const int gap = columns ? columnGap : rowGap;
			const int count = columns ? columnCount : rowCount;
			int maxSpan = 0;
			for (const auto &p : placements) maxSpan = std::max(maxSpan, columns ? p.column.span : p.row.span);
			for (int span = 1; span <= maxSpan; ++span) {
				int planned[kMaxGridLayoutTracks] = {};
				std::copy(sizes, sizes + count, planned);
				for (int i = 0; i < childCount; ++i) {
					const auto &p = columns ? placements[i].column : placements[i].row;
					if (p.span != span) continue;
					const Node &child = nodes_[children[i]];
					const bool horizontal = columns != vertical;
					const int size = horizontal ? child.layout.width + child.computedStyle().margin[1] + child.computedStyle().margin[3]
					                            : child.layout.height + child.computedStyle().margin[0] + child.computedStyle().margin[2] + placements[i].shim;
					int occupied = (span - 1) * gap, autos = 0;
					for (int t = p.start; t < p.end; ++t) {
						occupied += types[t] == 1 ? values[t] : sizes[t];
						if (types[t] == 0) ++autos;
					}
					int extra = size - occupied;
					for (int t = p.start; t < p.end && extra > 0 && autos; ++t) {
						if (types[t] != 0) continue;
						const int amount = extra / autos;
						planned[t] = std::max(planned[t], sizes[t] + amount);
						extra -= amount; --autos;
					}
				}
				std::copy(planned, planned + count, sizes);
			}
		}

		int columnSizes[kMaxGridLayoutTracks] = {0};
		int rowSizes[kMaxGridLayoutTracks] = {0};
		computeTrackSizes(columnCount, columnTypes, columnValues, autoColumns, vertical ? padHeight : padWidth, columnGap, columnSizes);
		computeTrackSizes(rowCount, rowTypes, rowValues, autoRows, vertical ? padWidth : padHeight, rowGap, rowSizes);
		if (allowAutosizeParent && !hasExplicitWidth(node_) &&
		    columnTemplate.count == 0 && columnCount == 1 &&
		    writingMode(node_) == 0 && node_.computedStyle().justify_content == 0) columnSizes[0] = padWidth;

		if (allowAutosizeParent && !hasExplicitWidth(node_)) {
			int width = boxInset(node_.computedStyle(), 1) + boxInset(node_.computedStyle(), 3);
			width += vertical ? gridTrackTotalSize(rowCount, rowSizes, rowGap) : gridTrackTotalSize(columnCount, columnSizes, columnGap);
			node_.layout.width = clampLayoutSize(node_, width, true);
		}
		if (allowAutosizeParent && !hasExplicitHeight(node_)) {
			int height = boxInset(node_.computedStyle(), 0) + boxInset(node_.computedStyle(), 2);
			height += vertical ? gridTrackTotalSize(columnCount, columnSizes, columnGap) : gridTrackTotalSize(rowCount, rowSizes, rowGap);
			node_.layout.height = clampLayoutSize(node_, height, false);
		}
		// Auto-height grids first derive their size from intrinsic tracks.
		// A definite size (including one assigned by the parent) can then
		// contribute free space without making an auto-sized grid fill its parent.
		padWidth = paddedWidth();
		padHeight = paddedHeight();
		stretchAutoGridTracks(columnCount, columnTypes, columnSizes, vertical ? padHeight : padWidth, columnGap, node_.computedStyle().justify_content);
		stretchAutoGridTracks(rowCount, rowTypes, rowSizes, vertical ? padWidth : padHeight, rowGap, node_.computedStyle().align_content);

		int rowY[kMaxGridLayoutTracks] = {0};
		int columnX[kMaxGridLayoutTracks] = {0};
		const int columnTotal = gridTrackTotalSize(columnCount, columnSizes, columnGap);
		const int rowTotal = gridTrackTotalSize(rowCount, rowSizes, rowGap);
		int columnPosition = 0, rowPosition = 0;
		for (int i = 0; i < columnCount; ++i) {
			columnX[i] = columnPosition + gridContentOffset(vertical ? padHeight : padWidth, columnTotal, node_.computedStyle().justify_content, i, columnCount);
			columnPosition += columnSizes[i] + columnGap;
		}
		for (int i = 0; i < rowCount; ++i) {
			rowY[i] = rowPosition + gridContentOffset(vertical ? padWidth : padHeight, rowTotal, node_.computedStyle().align_content, i, rowCount);
			rowPosition += rowSizes[i] + rowGap;
		}

		auto &rare = ensureRareData(id_);
		if (!rare.gridLayout) rare.gridLayout = std::make_unique<GridTrackLayout>();
		auto &tracks = *rare.gridLayout;
		tracks.columnOrigin = columnOrigin; tracks.rowOrigin = rowOrigin;
		tracks.columnStart.assign(columnX, columnX + columnCount);
		tracks.rowStart.assign(rowY, rowY + rowCount);
		tracks.columnEnd.resize(columnCount); tracks.rowEnd.resize(rowCount);
		for (int i = 0; i < columnCount; ++i) tracks.columnEnd[i] = columnX[i] + columnSizes[i];
		for (int i = 0; i < rowCount; ++i) tracks.rowEnd[i] = rowY[i] + rowSizes[i];
		for (int i = 0; i < childCount; ++i) {
			const auto &p = placements[i];
			const int child = children[i];
			Node &childNode = nodes_[child];
			int cellX, cellY, cellWidth, cellHeight;
			gridPhysicalRange(node_, true, columnX[p.column.start], tracks.columnEnd[p.column.end - 1], vertical ? cellY : cellX, vertical ? cellHeight : cellWidth);
			gridPhysicalRange(node_, false, rowY[p.row.start], tracks.rowEnd[p.row.end - 1], vertical ? cellX : cellY, vertical ? cellWidth : cellHeight);
			engine_.layoutNode(child, cellWidth, cellHeight);
			const int inlineAlign = (GEA_CSS_JUSTIFY_SELF ? rstyle(childNode.computedStyle()).justify_self : -1) >= 0 ? (GEA_CSS_JUSTIFY_SELF ? rstyle(childNode.computedStyle()).justify_self : -1) : node_.computedStyle().justify_items;
			const int blockAlign = childNode.computedStyle().align_self >= 0 ? childNode.computedStyle().align_self : node_.computedStyle().align_items;
			const int alignX = vertical ? blockAlign : inlineAlign;
			const int alignY = vertical ? inlineAlign : blockAlign;
			stretchGridChild(child, childNode, cellWidth, cellHeight, alignX, alignY);

			int x = cellX + childNode.computedStyle().margin[3];
			int y = cellY + childNode.computedStyle().margin[0];
			const int freeX = cellWidth - childNode.layout.width - childNode.computedStyle().margin[1] - childNode.computedStyle().margin[3];
			const int freeY = cellHeight - childNode.layout.height - childNode.computedStyle().margin[0] - childNode.computedStyle().margin[2];
			const int usedX = usedGridAlignment(node_, childNode, alignX, freeX, true);
			const int usedY = usedGridAlignment(node_, childNode, alignY, freeY, false);
			// Auto margins consume positive free space before self-alignment and
			// suppress it even when the item overflows the grid area.
			if (childNode.computedStyle().margin_auto & 10) {
				if (freeX > 0 && (childNode.computedStyle().margin_auto & 8))
					x += (childNode.computedStyle().margin_auto & 2) ? freeX / 2 : freeX;
			} else if (usedX == 1) x += freeX / 2;
			else if (usedX == 2) x += freeX;
			if (childNode.computedStyle().margin_auto & 5) {
				if (freeY > 0 && (childNode.computedStyle().margin_auto & 1))
					y += (childNode.computedStyle().margin_auto & 4) ? freeY / 2 : freeY;
			} else if (!vertical && (alignY & 15) == 5) y += p.shim;
			else if (usedY == 1) y += freeY / 2;
			else if (usedY == 2) y += freeY;
			childNode.layout.x = x;
			childNode.layout.y = y;
		}
	#else
	(void)children;
	(void)childCount;
	(void)padWidth;
	(void)padHeight;
	(void)allowAutosizeParent;
#endif
}

	void prepareOwnSize()
	{
		int contentWidth = resolvedStyleWidth(node_, availWidth_);
		int contentHeight = resolvedStyleHeight(node_, availHeight_);
		if (!hasExplicitWidth(node_)) {
			contentWidth -= node_.computedStyle().margin[1] + node_.computedStyle().margin[3];
		}
		if (!hasExplicitHeight(node_)) {
			contentHeight -= node_.computedStyle().margin[0] + node_.computedStyle().margin[2];
		}

		if (hasExplicitWidth(node_)) contentWidth = contentSizeToBorderSize(node_.computedStyle(), contentWidth, true);
		if (hasExplicitHeight(node_)) contentHeight = contentSizeToBorderSize(node_.computedStyle(), contentHeight, false);
		node_.layout.width = clampLayoutSize(node_, contentWidth, true);
		node_.layout.height = clampLayoutSize(node_, contentHeight, false);
		// Resolve a definite ratio-derived axis before measuring percentage
		// descendants. Final sizing can still grow to the content-based minimum.
		if (preferredRatio(node_) > 0) {
			if (hasExplicitWidth(node_) && !hasExplicitHeight(node_))
				node_.layout.height = clampLayoutSize(node_, ratioTransferredSize(node_, node_.layout.width, false), false);
			else if (hasExplicitHeight(node_) && !hasExplicitWidth(node_))
				node_.layout.width = clampLayoutSize(node_, ratioTransferredSize(node_, node_.layout.height, true), true);
		}
	}

	int paddedWidth() const
	{
		int width = node_.layout.width - boxInset(node_.computedStyle(), 1) - boxInset(node_.computedStyle(), 3);
		return width < 0 ? 0 : width;
	}

	int paddedHeight() const
	{
		int height = node_.layout.height - boxInset(node_.computedStyle(), 0) - boxInset(node_.computedStyle(), 2);
		return height < 0 ? 0 : height;
	}

	void autosizeEmptyNode()
	{
		if (!hasExplicitWidth(node_)) node_.layout.width = boxInset(node_.computedStyle(), 1) + boxInset(node_.computedStyle(), 3);
		if (!hasExplicitHeight(node_)) node_.layout.height = boxInset(node_.computedStyle(), 0) + boxInset(node_.computedStyle(), 2);
		// A contentless inline box on a line spans its font's content area (CSS
		// 2.2 10.6.1); a flex or grid item is blockified and stays empty.
		if (node_.parent >= 0 && nodes_[node_.parent].computedStyle().display == kDisplayBlock && !nodes_[node_.parent].computedStyle().flex_direction_explicit &&
		    !node_.computedStyle().float_side && !isOutOfFlowPosition(node_.computedStyle().position) && contentlessInlineBox(node_)) {
			const auto metrics = TextRenderer::inlineFontMetrics(node_.computedStyle());
			node_.layout.height = clampLayoutExtent(metrics.ascent + metrics.descent);
		}
		node_.layout.width = clampLayoutSize(node_, node_.layout.width, true);
		node_.layout.height = clampLayoutSize(node_, node_.layout.height, false);
#if GEA_CSS_SCROLLING
		// A <virtual-list>'s scroll geometry is owned by
		// applyVirtualListContentHeight() (invoked right after this in the
		// empty-node branch). Its recycled slot pool is entirely
		// position:absolute, so collectChildren() returns 0 and a scrollable
		// virtual-list lands here — resetting scroll_y/scroll_content_height
		// would wipe the scroll position on every relayout the moment the store
		// rewrites its slots.
		if (node_.type != NodeType::VirtualList) {
			node_.layout.scroll_content_width = node_.layout.width;
			node_.layout.scroll_content_height = node_.layout.height;
			node_.layout.scroll_x = 0;
			node_.layout.scroll_y = 0;
		}
#endif
	}

	void updateScrollContentSize()
	{
#if GEA_CSS_SCROLLING
		// A <virtual-list>'s scroll geometry is owned by
		// applyVirtualListContentHeight() (scroll_content_height = itemCount *
		// rowHeight). Its real children are the recycled, position:absolute slot
		// pool, which this children-bottom walk skips — so running here would
		// collapse scroll_content_height to the node height, force maxScroll to
		// 0, and clamp scroll_y back to 0 on every relayout (wiping the scroll
		// position the moment the store rewrites its slots).
		if (node_.type == NodeType::VirtualList) return;
		int contentWidth = node_.layout.width;
		int contentHeight = node_.layout.height;
		visitFormattingChildren(nodes_, id_, [&](int child) {
			Node &childNode = nodes_[child];
			if (isCollapsedFlexItem(childNode) || isLayoutExcluded(childNode) || isOutOfFlowPosition(childNode.computedStyle().position)) return;
			// A visible axis contributes descendant overflow; a clipping axis
			// traps it at this child's border box independently of the other axis.
			const int width = overflowX(childNode.computedStyle()) == 0 ? std::max<int>(childNode.layout.width, childNode.layout.scroll_content_width) : childNode.layout.width;
			const int height = overflowY(childNode.computedStyle()) == 0 ? std::max<int>(childNode.layout.height, childNode.layout.scroll_content_height) : childNode.layout.height;
			const int right = childNode.layout.x + width + childNode.computedStyle().margin[1] + boxInset(node_.computedStyle(), 1);
			if (right > contentWidth) contentWidth = right;
			const int bottom = childNode.layout.y + height + childNode.computedStyle().margin[2] + boxInset(node_.computedStyle(), 2);
			if (bottom > contentHeight) contentHeight = bottom;
		});
		node_.layout.scroll_content_width = contentWidth;
		node_.layout.scroll_content_height = contentHeight;

		int maxScrollX = node_.layout.scroll_content_width - node_.layout.width;
		if (maxScrollX < 0) maxScrollX = 0;
		if (!scrollsOverflowX(node_.computedStyle())) {
			node_.layout.scroll_x = 0;
		} else {
			if (node_.layout.scroll_x < 0) node_.layout.scroll_x = 0;
			if (node_.layout.scroll_x > maxScrollX) node_.layout.scroll_x = maxScrollX;
		}

		int maxScroll = node_.layout.scroll_content_height - node_.layout.height;
		if (maxScroll < 0) maxScroll = 0;
		if (!scrollsOverflowY(node_.computedStyle())) {
			node_.layout.scroll_y = 0;
		} else {
			if (node_.layout.scroll_y < 0) node_.layout.scroll_y = 0;
			if (node_.layout.scroll_y > maxScroll) node_.layout.scroll_y = maxScroll;
		}
	#else

#endif
}

	// A <virtual-list> only materializes a small pool of real child slot nodes
	// but scrolls over a virtual content height of itemCount * rowHeight. The
	// row height comes from the first slot's resolved CSS height, so the app
	// controls it purely through the template's stylesheet.
	void applyVirtualListContentHeight()
	{
#if GEA_CSS_SCROLLING
		if (node_.type != NodeType::VirtualList) return;
		int rowHeight = 0;
		for (int child = node_.first_child; child >= 0; child = nodes_[child].next_sibling) {
			if (isLayoutExcluded(nodes_[child])) continue;
			rowHeight = nodes_[child].layout.height;
			break;
		}
		int content = VirtualListRenderer::virtualContentHeight(id_, rowHeight);
		if (content < node_.layout.height) content = node_.layout.height;
		node_.layout.scroll_content_width = node_.layout.width;
		node_.layout.scroll_content_height = content;
		node_.layout.scroll_x = 0;
		int maxScroll = node_.layout.scroll_content_height - node_.layout.height;
		if (maxScroll < 0) maxScroll = 0;
		if (node_.layout.scroll_y < 0) node_.layout.scroll_y = 0;
		if (node_.layout.scroll_y > maxScroll) node_.layout.scroll_y = maxScroll;
	#else

#endif
}

	void captureBlockStaticPositions()
	{
		for (int c = node_.first_child; c >= 0; c = nodes_[c].next_sibling)
			if (!isLayoutExcluded(nodes_[c]) && isOutOfFlowPosition(nodes_[c].computedStyle().position)) layoutState(c).static_block_axis = 0;
		if (node_.computedStyle().display != kDisplayBlock || node_.computedStyle().flex_direction_explicit ||
		    (LayoutEngine::isInlineLevelNode(node_) && !isAtomicInline(node_.computedStyle()) && !isOutOfFlowPosition(node_.computedStyle().position))) return;
		const bool vertical = writingMode(node_) != 0;
		const bool reversed = vertical && gridAxisReversed(node_, true);
		int cursor = boxInset(node_.computedStyle(), blockMarginSide(false)) + contentShift_;
		bool first = true;
		CollapsedMargin pending;
		visitFormattingChildren(nodes_, id_, [&](int id) {
			Node &child = nodes_[id];
			if (isLayoutExcluded(child)) return;
			if (isOutOfFlowPosition(child.computedStyle().position)) {
				// An inline-level box that no line box placed (inlineStaticPosition)
				// starts a hypothetical line here, where a block-level one would.
				if (child.parent != id_) return;
				const int edge = cursor + (first && collapsesWithChildren(id_, false) ? 0 : pending.value());
				auto &persistent = layoutState(id);
				persistent.static_block_start = clampInt16(reversed ? node_.layout.width - edge : edge);
				persistent.static_block_axis = vertical ? 2 : 1;
				if (!vertical && LayoutEngine::isCssInlineLevelBox(child, true)) captureHypotheticalLine(id, edge);
				return;
			}
			if (child.computedStyle().float_side || suppressAnonymousWhitespace(nodes_, child.parent, id)) return;
			if (blockBox(child) && collapsesThrough(id)) {
				pending.add(childEdgeMargin(id_, id, false));
				return;
			}
			const int end = vertical ? (reversed ? node_.layout.width - child.layout.x : child.layout.x + child.layout.width)
			                         : child.layout.y + child.layout.height;
			cursor = blockBox(child) ? end : std::max(cursor, end);
			pending = blockBox(child) ? childEdgeMargin(id_, id, true) : CollapsedMargin{};
			first = false;
		});
	}

	// An inline-level box that no line placed would open an empty line at edge:
	// the floats before it shorten that line and text-align places the static
	// position on it. In a right-to-left block the box's right edge meets it
	// (CSS 2.2 10.3.7).
	void captureHypotheticalLine(int id, int edge)
	{
		if (const NodeRareData *rare = rareDataFor(id); rare && rare->inlineStaticPosition.valid) return;
		int left = boxInset(node_.computedStyle(), 3), right = node_.layout.width - boxInset(node_.computedStyle(), 1);
		for (int f = node_.first_child; f >= 0 && f != id; f = nodes_[f].next_sibling) {
			const Node &box = nodes_[f];
			if (!box.computedStyle().float_side || isDisplayNone(box.computedStyle()) || isOutOfFlowPosition(box.computedStyle().position)) continue;
			if (edge < box.layout.y - box.computedStyle().margin[0] || edge >= box.layout.y + box.layout.height + box.computedStyle().margin[2]) continue;
			if (box.computedStyle().float_side == 1) left = std::max(left, box.layout.x + box.layout.width + box.computedStyle().margin[1]);
			else right = std::min(right, box.layout.x - box.computedStyle().margin[3]);
		}
		right = std::max(left, right);
		const int align = LayoutEngine::physicalTextAlign(node_);
		auto &position = ensureRareData(id).inlineStaticPosition;
		position = InlineStaticPosition{};
		position.x = clampInt16(align == 1 ? left + (right - left) / 2 : align == 2 ? right : left);
		position.y = clampInt16(edge);
		position.flowNode = static_cast<std::int16_t>(id_);
		position.anchorRight = rightToLeft(node_);
		position.valid = true;
	}

	// CSS Align 3: center or end align-content on a block container moves its
	// in-flow content down when its content box is taller; with no content, the
	// static positions of its absolute children move. Recomputed from the
	// content's current top, so a second call leaves it where it is.
	int contentShift_ = 0;
	void alignBlockContent()
	{
		contentShift_ = 0;
		const int keyword = node_.computedStyle().align_content & 15;
		const bool center = keyword == 1 || keyword == 4 || keyword == kAlignSpaceEvenly, end = keyword == 2 || keyword == kAlignEnd;
		// An automatic height already fits the content, floats included.
		if ((!center && !end) || (!hasExplicitHeight(node_) && node_.computedStyle().min_height <= 0) ||
		    node_.computedStyle().display != kDisplayBlock || node_.computedStyle().flex_direction_explicit ||
		    inlineBoxView(node_) || writingMode(node_) != 0 || overflowEstablishesContext(node_.computedStyle()) || isMulticolContainer(node_)) return;
		const int top = boxInset(node_.computedStyle(), 0);
		int first = INT_MAX, last = top;
		for (int c = node_.first_child; c >= 0; c = nodes_[c].next_sibling) {
			const Node &child = nodes_[c];
			if (isDisplayNone(child.computedStyle()) || isOutOfFlowPosition(child.computedStyle().position) || suppressAnonymousWhitespace(nodes_, id_, c)) continue;
			first = std::min(first, child.layout.y - child.computedStyle().margin[0]);
			last = std::max(last, child.layout.y + child.layout.height + child.computedStyle().margin[2]);
		}
		if (first == INT_MAX) first = top;
		const int free = node_.layout.height - boxInsets(node_.computedStyle(), false) - (last - first);
		if (free <= 0) return;
		contentShift_ = end ? free : roundedHalf(free);
		const int delta = top + contentShift_ - first;
		if (!delta) return;
		for (int c = node_.first_child; c >= 0; c = nodes_[c].next_sibling) {
			Node &child = nodes_[c];
			if (isDisplayNone(child.computedStyle()) || isOutOfFlowPosition(child.computedStyle().position)) continue;
			child.layout.y = clampInt16(child.layout.y + delta);
		}
	}

	void positionAbsoluteChildren()
	{
		alignBlockContent();
		captureBlockStaticPositions();
		for (int child = node_.first_child; child >= 0; child = nodes_[child].next_sibling) {
			Node &childNode = nodes_[child];
			if (isLayoutExcluded(childNode) || !isOutOfFlowPosition(childNode.computedStyle().position)) continue;

			int childAvailWidth, childAvailHeight;
			int areaX, areaY;
			LayoutEngine::absoluteContainingArea(node_, childNode, areaX, areaY, childAvailWidth, childAvailHeight);
			engine_.layoutNode(child, childAvailWidth, childAvailHeight);
			stretchAbsoluteChild(child, childNode, childAvailWidth, childAvailHeight);
			positionAbsoluteChild(childNode);
		}
	}

	// A positioned inline split into fragments across this block's lines is
	// the containing block of its out-of-flow descendants: the rect from its
	// first fragment's inline-start and block-start edges to its last fragment's
	// inline-end and block-end edges (CSS Position 3, 3.2). Its box, otherwise
	// empty at its parent's origin, takes that rect, its in-flow content keeps
	// its place, and its out-of-flow children are positioned against it; those
	// of the unpositioned inlines split inside it follow in the global pass.
	void positionFragmentedInlineChildren()
	{
		if (!splitInlineChildren_) return;
		auto containsOutOfFlow = [&](auto &&self, int parent) -> bool {
			for (int k = nodes_[parent].first_child; k >= 0; k = nodes_[k].next_sibling) {
				if (isDisplayNone(nodes_[k].computedStyle())) continue;
				if (isOutOfFlowPosition(nodes_[k].computedStyle().position) ||
				    (splitInlineWrapper(nodes_, k) && !establishesAbsoluteContainingBlock(nodes_[k]) && self(self, k))) return true;
			}
			return false;
		};
		auto visit = [&](auto &&self, int parent, int originX, int originY) -> void {
			for (int c = nodes_[parent].first_child; c >= 0; c = nodes_[c].next_sibling) {
				if (!splitInlineWrapper(nodes_, c)) continue;
				Node &wrapper = nodes_[c];
				int x = originX + wrapper.layout.x, y = originY + wrapper.layout.y;
				int rect[4];
				if (establishesAbsoluteContainingBlock(wrapper) && containsOutOfFlow(containsOutOfFlow, c) && fragmentRect(c, x, y, rect)) {
					const int dx = rect[0] - x, dy = rect[1] - y;
					wrapper.layout.x = clampInt16(wrapper.layout.x + dx);
					wrapper.layout.y = clampInt16(wrapper.layout.y + dy);
					wrapper.layout.width = clampLayoutExtent(rect[2]);
					wrapper.layout.height = clampLayoutExtent(rect[3]);
					for (int k = wrapper.first_child; k >= 0; k = nodes_[k].next_sibling) {
						if (isOutOfFlowPosition(nodes_[k].computedStyle().position)) continue;
						nodes_[k].layout.x = clampInt16(nodes_[k].layout.x - dx);
						nodes_[k].layout.y = clampInt16(nodes_[k].layout.y - dy);
					}
					x = rect[0];
					y = rect[1];
					LayoutNodePass wrapperPass(engine_, c, rect[2], rect[3]);
					wrapperPass.positionAbsoluteChildren();
				}
				self(self, c, x, y);
			}
		};
		visit(visit, id_, 0, 0);
	}

	// The fragments of a split inline at (originX, originY): x, y, width and
	// height from its first in-flow inline content to its last.
	bool fragmentRect(int wrapper, int originX, int originY, int rect[4]) const
	{
		struct Leaf { int id, x, y; };
		Leaf first{-1, 0, 0}, last{-1, 0, 0};
		auto walk = [&](auto &&self, int parent, int ox, int oy) -> void {
			for (int c = nodes_[parent].first_child; c >= 0; c = nodes_[c].next_sibling) {
				const Node &child = nodes_[c];
				if (isDisplayNone(child.computedStyle()) || isOutOfFlowPosition(child.computedStyle().position) || child.computedStyle().float_side ||
				    isLineBreak(child) || blockBox(child) || suppressAnonymousWhitespace(nodes_, parent, c)) continue;
				if (child.type == NodeType::Text && child.text.find_first_not_of(" \t\r\n\f") == std::string::npos) continue;
				if (splitInlineWrapper(nodes_, c)) {
					self(self, c, ox + child.layout.x, oy + child.layout.y);
					continue;
				}
				if (first.id < 0) first = {c, ox + child.layout.x, oy + child.layout.y};
				last = {c, ox + child.layout.x, oy + child.layout.y};
			}
		};
		walk(walk, wrapper, originX, originY);
		if (first.id < 0) return false;
		const Node &a = nodes_[first.id], &b = nodes_[last.id];
		int firstLeft, firstRight, firstLastLeft, firstLastRight, lastFirstLeft, lastFirstRight, lastLeft, lastRight;
		inlineExtent(a, first.x, firstLeft, firstRight, firstLastLeft, firstLastRight);
		inlineExtent(b, last.x, lastFirstLeft, lastFirstRight, lastLeft, lastRight);
		int left = firstLeft, right = lastRight;
		// The fragments run in the direction of the block's lines, whatever the
		// inline's own (as LayoutNG builds this rect).
		if (rightToLeft(node_)) {
			// Lines keep their items in left-to-right order, so the first line's
			// right edge and the last line's left edge are the extremes of the
			// items sharing those lines.
			left = lastLeft;
			right = firstRight;
			const int lastBottom = last.y + b.layout.height;
			auto extremes = [&](auto &&self, int parent, int ox, int oy) -> void {
				for (int c = nodes_[parent].first_child; c >= 0; c = nodes_[c].next_sibling) {
					const Node &child = nodes_[c];
					if (isDisplayNone(child.computedStyle()) || isOutOfFlowPosition(child.computedStyle().position) || child.computedStyle().float_side ||
					    isLineBreak(child) || blockBox(child) || suppressAnonymousWhitespace(nodes_, parent, c)) continue;
					if (child.type == NodeType::Text && child.text.find_first_not_of(" \t\r\n\f") == std::string::npos) continue;
					const int x = ox + child.layout.x, y = oy + child.layout.y;
					if (splitInlineWrapper(nodes_, c)) {
						self(self, c, x, y);
						continue;
					}
					int startFirst, endFirst, startLast, endLast;
					inlineExtent(child, x, startFirst, endFirst, startLast, endLast);
					if (y == first.y) right = std::max(right, endFirst);
					if (y + child.layout.height == lastBottom) left = std::min(left, startLast);
				}
			};
			extremes(extremes, wrapper, originX, originY);
		}
		rect[0] = left;
		rect[1] = first.y;
		rect[2] = std::max(0, right - left);
		rect[3] = std::max(0, last.y + b.layout.height - first.y);
		return true;
	}

	// The x ranges an inline item's first and last line actually cover. A text
	// run's box can be wider than its glyphs (a lone run fills its line for
	// text-align), so text is measured again from where its first line starts.
	void inlineExtent(const Node &item, int x, int &firstStart, int &firstEnd, int &lastStart, int &lastEnd) const
	{
		firstStart = lastStart = x;
		firstEnd = lastEnd = x + item.layout.width;
		if (item.type != NodeType::Text) return;
		const int contentLeft = boxInset(node_.computedStyle(), 3);
		const int lineStart = x + std::max<int>(0, item.layout.inline_indent);
		const int contentWidth = paddedWidth();
		const InlineFlowMeasure m = TextRenderer::measureInlineFlow(item, contentWidth - (lineStart - contentLeft), contentWidth, true);
		if (m.lineCount <= 0) return;
		const int hang = FlexLayoutPass::hangingSpace(item);
		const int firstWidth = m.firstLineWidth - (m.lineCount == 1 ? hang : m.firstLineTrailingSpace);
		const int lastWidth = m.lastLineWidth - hang;
		// Unless the line layout placed it, the drawer aligns each line in the box.
		const int align = (item.render.inline_baseline & 2) ? 0 : LayoutEngine::physicalTextAlign(item);
		const int box = item.layout.width - boxInsets(item.computedStyle(), true);
		const auto offset = [&](int width) { return std::max(0, align == 1 ? (box - width) / 2 : align == 2 ? box - width : 0); };
		firstStart = lineStart + offset(firstWidth);
		firstEnd = firstStart + firstWidth;
		lastStart = m.lineCount == 1 ? firstStart : x + offset(lastWidth);
		lastEnd = lastStart + lastWidth;
	}

	// An automatic size with both insets set, or a stretch size, fills the
	// inset-modified containing block (CSS Position 3, 3.5; an unset inset
	// takes the edge).
	void stretchAbsoluteChild(int child, Node &childNode, int childAvailWidth, int childAvailHeight)
	{
		bool resized = false;
		if (!hasExplicitWidth(childNode) && !isIntrinsicSizeExpression(childNode.computedStyle().width_expression) &&
		    ((hasPositionOffset<3>(childNode) && hasPositionOffset<1>(childNode)) || childNode.computedStyle().width_expression == kSizeStretch)) {
			int width = childAvailWidth - resolvedPositionOffsetWithBasis<3>(childNode, childAvailWidth) - resolvedPositionOffsetWithBasis<1>(childNode, childAvailWidth) -
			            childNode.computedStyle().margin[1] - childNode.computedStyle().margin[3];
			if (width < 0) width = 0;
			width = clampLayoutSize(childNode, width, true);
			if (childNode.layout.width != width) {
				childNode.layout.width = width;
				resized = true;
			}
		}

		if (!hasExplicitHeight(childNode) && !isIntrinsicSizeExpression(childNode.computedStyle().height_expression) &&
		    ((hasPositionOffset<0>(childNode) && hasPositionOffset<2>(childNode)) || childNode.computedStyle().height_expression == kSizeStretch)) {
			int height = childAvailHeight - resolvedPositionOffsetWithBasis<0>(childNode, childAvailHeight) - resolvedPositionOffsetWithBasis<2>(childNode, childAvailHeight) -
			             childNode.computedStyle().margin[0] - childNode.computedStyle().margin[2];
			if (height < 0) height = 0;
			height = clampLayoutSize(childNode, height, false);
			if (childNode.layout.height != height) {
				childNode.layout.height = height;
				resized = true;
			}
		}

		if (resized) engine_.repositionChildren(child);
	}

	void positionAbsoluteChild(Node &childNode)
	{
		int x, y, width, height;
		LayoutEngine::absoluteContainingArea(node_, childNode, x, y, width, height);
		int offset = 0;
		if (hasPositionOffset<3>(childNode) && hasPositionOffset<1>(childNode) &&
		    insetAlignedOffset(node_, childNode, true, width, resolvedPositionOffsetWithBasis<3>(childNode, width),
		                       resolvedPositionOffsetWithBasis<1>(childNode, width), offset))
			childNode.layout.x = x + offset;
		else if (hasPositionOffset<3>(childNode)) childNode.layout.x = x + resolvedPositionOffsetWithBasis<3>(childNode, width) + childNode.computedStyle().margin[3];
		else if (hasPositionOffset<1>(childNode)) childNode.layout.x = x + width - childNode.layout.width - resolvedPositionOffsetWithBasis<1>(childNode, width) - childNode.computedStyle().margin[1];
		else childNode.layout.x = alignedAbsoluteChildPosition(childNode, true);
		if (hasPositionOffset<0>(childNode) && hasPositionOffset<2>(childNode) &&
		    insetAlignedOffset(node_, childNode, false, height, resolvedPositionOffsetWithBasis<0>(childNode, height),
		                       resolvedPositionOffsetWithBasis<2>(childNode, height), offset))
			childNode.layout.y = y + offset;
		else if (hasPositionOffset<0>(childNode)) childNode.layout.y = y + resolvedPositionOffsetWithBasis<0>(childNode, height) + childNode.computedStyle().margin[0];
		else if (hasPositionOffset<2>(childNode)) childNode.layout.y = y + height - childNode.layout.height - resolvedPositionOffsetWithBasis<2>(childNode, height) - childNode.computedStyle().margin[2];
		else childNode.layout.y = alignedAbsoluteChildPosition(childNode, false);
	}

	int alignedAbsoluteChildPosition(const Node &childNode, bool horizontal) const
	{
		return LayoutEngine::alignedAbsoluteOffset(node_, childNode, horizontal);
	}

	void applyRelativeOffsets()
	{
		auto apply = [&](auto &&self, int parent) -> void {
			for (int child = nodes_[parent].first_child; child >= 0; child = nodes_[child].next_sibling) {
				Node &childNode = nodes_[child];
				if (isLayoutExcluded(childNode)) continue;
				if (splitInlineChildren_ && splitInlineWrapper(nodes_, child)) self(self, child);
				if (childNode.computedStyle().position != 2) continue;
				if (hasPositionOffset<0>(childNode))
					childNode.layout.y += resolvedRelativePositionOffset<0>(childNode);
				else if (hasPositionOffset<2>(childNode))
					childNode.layout.y -= resolvedRelativePositionOffset<2>(childNode);
				if (hasPositionOffset<3>(childNode))
					childNode.layout.x += resolvedRelativePositionOffset<3>(childNode);
				else if (hasPositionOffset<1>(childNode))
					childNode.layout.x -= resolvedRelativePositionOffset<1>(childNode);
			}
		};
		apply(apply, id_);
	}

	template <int side>
	bool hasPositionOffset(const Node &node) const
	{
		return GEA_CSS_POSITION_PX(node.computedStyle(), side) != kUnset || GEA_CSS_POSITION_PERCENT(node.computedStyle(), side) != kUnset;
	}

	template <int side>
	int resolvedPositionOffset(const Node &node) const
	{
		return resolvedPositionOffsetWithBasis<side>(node, (side == 0 || side == 2) ? node_.layout.height : node_.layout.width);
	}

	template <int side>
	int resolvedRelativePositionOffset(const Node &node) const
	{
		int basis = (side == 0 || side == 2) ? node_.layout.height : node_.layout.width;
		if (isDisplayGrid(node_.computedStyle())) {
			basis = (side == 0 || side == 2) ? node.layout.height : node.layout.width;
		}
		return resolvedPositionOffsetWithBasis<side>(node, basis);
	}

	template <int side>
	int resolvedPositionOffsetWithBasis(const Node &node, int percentBasis) const
	{
		int offset = positionPxOffset<side>(node);
		const int percent = GEA_CSS_POSITION_PERCENT(node.computedStyle(), side);
		if (percent != kUnset) {
			const int numerator = percentBasis * percent;
			offset += (numerator + (numerator >= 0 ? 500 : -500)) / 1000;
		}
		return offset;
	}

	LayoutEngine &engine_;
	int id_ = 0;
	int availWidth_ = 0;
	int availHeight_ = 0;
	Node *nodes_ = nullptr;
	Node &node_;
};

bool establishesTransformContainingBlock(const Node &node)
{
	if (!ViewRenderer::isTransformableBox(node)) return false;
	// A hidden back face in a 3D rendering context makes the box a containing
	// block (and a stacking context, ChildZSorter::effectGroup), as browsers do.
	if (node.computedStyle().backface_hidden && node.parent >= 0 && preserves3D(Tree::instance().nodes()[node.parent].computedStyle())) return true;
	const auto &r = rstyle(node.computedStyle());
	return r.translate_present || r.transform_present || r.rotate_present || r.scale_present || r.filter_present || r.transform_preserve_3d ||
	    r.transform_rotate || r.transform_rotate_x || r.transform_rotate_y ||
	    composedTranslateX(r) || composedTranslateY(r) || composedTranslateZ(r) ||
	    composedTranslateXPercent(r) || composedTranslateYPercent(r) ||
	    r.transform_scale_x != 1000 || r.transform_scale_y != 1000 || r.transform_scale_z != 1000 || r.perspective || r.filter_blur_radius;
}

bool establishesAbsoluteContainingBlock(const Node &node)
{
	// A <virtual-list> places its recycled row slots absolutely in its own
	// content space (top = index * itemHeight), so it is their containing block
	// whatever its authored position. Resolved against a positioned ancestor
	// instead, the rows of a list inside a card were placed against the card by
	// some passes and against the list by others, and drew outside the list.
	return isOutOfFlowPosition(node.computedStyle().position) || node.computedStyle().position == 2 ||
	       (GEA_CSS_STICKY && node.computedStyle().position == kPositionSticky) || node.type == NodeType::VirtualList ||
	       establishesTransformContainingBlock(node);
}

int containingBlockForAbsoluteNode(int node, int root, Node *nodes)
{
	if (nodes[node].computedStyle().position == kPositionFixed) {
		const int fixed = LayoutEngine::fixedContainingBlock(nodes[node]);
		return fixed >= 0 ? fixed : root;
	}
	for (int cursor = nodes[node].parent; cursor >= 0; cursor = nodes[cursor].parent) {
		if (establishesAbsoluteContainingBlock(nodes[cursor])) return cursor;
	}
	return root;
}

template <int side>
bool hasPositionOffsetValue(const Node &node)
{
	return GEA_CSS_POSITION_PX(node.computedStyle(), side) != kUnset || GEA_CSS_POSITION_PERCENT(node.computedStyle(), side) != kUnset;
}

template <int side>
int resolvedPositionOffsetForBasis(const Node &node, int percentBasis)
{
	int offset = positionPxOffset<side>(node);
	const int percent = GEA_CSS_POSITION_PERCENT(node.computedStyle(), side);
	if (percent != kUnset) {
		const int numerator = percentBasis * percent;
		offset += (numerator + (numerator >= 0 ? 500 : -500)) / 1000;
	}
	return offset;
}

bool insetStretched(const Node &node, bool horizontal)
{
	const ComputedStyle &style = node.computedStyle();
	if (node.type != NodeType::View || !isOutOfFlowPosition(style.position) || isLayoutExcluded(node)) return false;
	if (horizontal ? style.width != kUnset || style.width_expression >= 0 || style.width_percent != kUnset ||
	                     isIntrinsicSizeExpression(style.width_expression)
	               : style.height != kUnset || style.height_expression >= 0 || style.height_percent != kUnset ||
	                     isIntrinsicSizeExpression(style.height_expression)) return false;
	if (intrinsicSizeScope(node, horizontal) || flexBasisScope(node, horizontal) || preferredRatio(node) > 0) return false;
	return horizontal ? hasPositionOffsetValue<3>(node) && hasPositionOffsetValue<1>(node)
	                  : hasPositionOffsetValue<0>(node) && hasPositionOffsetValue<2>(node);
}

// Border-box size of an inset-stretched box in a containing block `basis` wide
// (or tall); the same arithmetic as stretchAbsoluteNodeToContainingBlock.
int insetStretchedBorderSize(const Node &node, bool horizontal, int basis)
{
	const ComputedStyle &style = node.computedStyle();
	const int size = horizontal
	    ? basis - resolvedPositionOffsetForBasis<3>(node, basis) - resolvedPositionOffsetForBasis<1>(node, basis) - style.margin[1] - style.margin[3]
	    : basis - resolvedPositionOffsetForBasis<0>(node, basis) - resolvedPositionOffsetForBasis<2>(node, basis) - style.margin[0] - style.margin[2];
	return std::max(size, boxInsets(style, horizontal));
}

void offsetFromAncestorToNode(int ancestor, int node, Node *nodes, int *outX, int *outY)
{
	int x = 0;
	int y = 0;
	for (int cursor = node; cursor >= 0 && cursor != ancestor; cursor = nodes[cursor].parent) {
		const Node &current = nodes[cursor];
		x += current.layout.x;
		y += current.layout.y;
		if (scrollsOverflowX(current.computedStyle())) x -= current.layout.scroll_x;
		if (scrollsOverflowY(current.computedStyle())) y -= current.layout.scroll_y;
	}
	*outX = x;
	*outY = y;
}

// See LayoutNodePass::stretchAbsoluteChild.
void stretchAbsoluteNodeToContainingBlock(int node, int containingWidth, int containingHeight, Node *nodes)
{
	Node &absolute = nodes[node];
	bool resized = false;
	if (!hasExplicitWidth(absolute) && !isIntrinsicSizeExpression(absolute.computedStyle().width_expression) &&
	    ((hasPositionOffsetValue<3>(absolute) && hasPositionOffsetValue<1>(absolute)) || absolute.computedStyle().width_expression == kSizeStretch)) {
		int width = containingWidth -
		            resolvedPositionOffsetForBasis<3>(absolute, containingWidth) -
		            resolvedPositionOffsetForBasis<1>(absolute, containingWidth) -
		            absolute.computedStyle().margin[1] - absolute.computedStyle().margin[3];
		if (width < 0) width = 0;
		width = clampLayoutSize(absolute, width, true);
		if (absolute.layout.width != width) {
			absolute.layout.width = width;
			resized = true;
		}
	}

	if (!hasExplicitHeight(absolute) && !isIntrinsicSizeExpression(absolute.computedStyle().height_expression) &&
	    ((hasPositionOffsetValue<0>(absolute) && hasPositionOffsetValue<2>(absolute)) || absolute.computedStyle().height_expression == kSizeStretch)) {
		int height = containingHeight -
		             resolvedPositionOffsetForBasis<0>(absolute, containingHeight) -
		             resolvedPositionOffsetForBasis<2>(absolute, containingHeight) -
		             absolute.computedStyle().margin[0] - absolute.computedStyle().margin[2];
		if (height < 0) height = 0;
		height = clampLayoutSize(absolute, height, false);
		if (absolute.layout.height != height) {
			absolute.layout.height = height;
			resized = true;
		}
	}

	if (resized) LayoutEngine::instance().repositionChildren(node);
}

void layoutAbsoluteNode(int node, int containing, int areaX, int areaWidth, int areaHeight, Node *nodes)
{
	Node &absolute = nodes[node];
	auto &engine = LayoutEngine::instance();
	const bool left = hasPositionOffsetValue<3>(absolute), right = hasPositionOffsetValue<1>(absolute);
	if (absolute.type != NodeType::View || writingMode(absolute) != 0 ||
	    hasExplicitWidth(absolute) || isIntrinsicSizeExpression(absolute.computedStyle().width_expression) ||
	    (left && right) || absolute.computedStyle().width_expression == kSizeStretch ||
	    (preferredRatio(absolute) > 0 && hasExplicitHeight(absolute))) {
#if GEA_CSS_WRITING_MODE
		// A vertical box's inline size is its height: with both vertical insets
		// it is known before its lines are laid out, and its width follows them.
		if (absolute.type == NodeType::View && writingMode(absolute) != 0 && !hasExplicitHeight(absolute) &&
		    !isIntrinsicSizeExpression(absolute.computedStyle().height_expression) &&
		    hasPositionOffsetValue<0>(absolute) && hasPositionOffsetValue<2>(absolute)) {
			const int height = areaHeight - resolvedPositionOffsetForBasis<0>(absolute, areaHeight) - resolvedPositionOffsetForBasis<2>(absolute, areaHeight) -
			                   absolute.computedStyle().margin[0] - absolute.computedStyle().margin[2];
			IntrinsicSizeScope scope(absolute, 0, false);
			scope.borderSize = clampLayoutSize(absolute, std::max(0, height), false);
			engine.layoutNode(node, areaWidth, areaHeight);
			return;
		}
#endif
		engine.layoutNode(node, areaWidth, areaHeight);
		return;
	}
	// Auto inline sizes shrink to fit the space from their resolved inset (or
	// static position) to the opposite containing-block edge. Keep the actual
	// containing width for percentages during the final used-width layout.
	IntrinsicSizeScope scope(absolute, 1);
	engine.layoutNode(node, 1, areaHeight, true);
	const int minimum = std::max(0, absolute.layout.width - boxInsets(absolute.computedStyle(), true));
	scope.constraint = 2;
	engine.layoutNode(node, 32767, areaHeight, true);
	const int maximum = std::max(minimum, absolute.layout.width - boxInsets(absolute.computedStyle(), true));
#if GEA_CSS_BOX_EXPRESSIONS
	resolveLayoutBoxLengths(node, areaWidth);
#endif
	int available = areaWidth - absolute.computedStyle().margin[3] - absolute.computedStyle().margin[1];
	if (left || right) {
		available -= (left ? resolvedPositionOffsetForBasis<3>(absolute, areaWidth) : resolvedPositionOffsetForBasis<1>(absolute, areaWidth));
	} else {
		int parentX = 0, parentY = 0;
		offsetFromAncestorToNode(containing, absolute.parent, nodes, &parentX, &parentY);
		const int staticX = parentX + engine.alignedAbsoluteOffset(nodes[absolute.parent], absolute, true);
		available = rightToLeft(nodes[absolute.parent])
		    ? staticX + absolute.layout.width - areaX - absolute.computedStyle().margin[3]
		    : areaX + areaWidth - staticX - absolute.computedStyle().margin[1];
	}
	const int edges = boxInsets(absolute.computedStyle(), true);
	scope.borderSize = edges + std::min(maximum, std::max(minimum, available - edges));
	scope.constraint = 0;
	engine.layoutNode(node, areaWidth, areaHeight);
}

void positionAbsoluteNodeInContainingBlock(int node, int containing, Node *nodes)
{
	Node &absolute = nodes[node];
	if (isLayoutExcluded(absolute)) return;
	const Node &containingNode = nodes[containing];
	const int parent = absolute.parent;
	if (parent < 0) return;
	if (LayoutEngine::isViewportFixed(absolute)) {
		const auto &persistent = layoutState(containing);
		const int width = persistent.memo_avail_w;
		const int height = persistent.memo_avail_h;
		LayoutEngine::instance().layoutNode(node, width, height);
		stretchAbsoluteNodeToContainingBlock(node, width, height, nodes);
		int staticX = LayoutEngine::alignedAbsoluteOffset(nodes[parent], absolute, true);
		int staticY = LayoutEngine::alignedAbsoluteOffset(nodes[parent], absolute, false);
		for (int id = parent; id >= 0; id = nodes[id].parent) {
			staticX += nodes[id].layout.x; staticY += nodes[id].layout.y;
			if (LayoutEngine::isViewportFixed(nodes[id])) break;
		}
		absolute.layout.x = hasPositionOffsetValue<3>(absolute) ? resolvedPositionOffsetForBasis<3>(absolute, width) + absolute.computedStyle().margin[3]
		    : hasPositionOffsetValue<1>(absolute) ? width - absolute.layout.width - resolvedPositionOffsetForBasis<1>(absolute, width) - absolute.computedStyle().margin[1] : staticX;
		absolute.layout.y = hasPositionOffsetValue<0>(absolute) ? resolvedPositionOffsetForBasis<0>(absolute, height) + absolute.computedStyle().margin[0]
		    : hasPositionOffsetValue<2>(absolute) ? height - absolute.layout.height - resolvedPositionOffsetForBasis<2>(absolute, height) - absolute.computedStyle().margin[2] : staticY;
		return;
	}

	int areaX, areaY, areaWidth, areaHeight;
	LayoutEngine::absoluteContainingArea(containingNode, absolute, areaX, areaY, areaWidth, areaHeight);
	// The provisional parent pass may have measured this box against a static
	// wrapper (or an as-yet-unsized grid). Resolve dimensions using the same
	// final containing block that supplies its insets. The static-position
	// rectangle still comes from the parent, but alignment must use the final
	// dimensions (for example, a percentage-sized child centered in a grid
	// whose containing block is an outer positioned ancestor).
	layoutAbsoluteNode(node, containing, areaX, areaWidth, areaHeight, nodes);
	stretchAbsoluteNodeToContainingBlock(node, areaWidth, areaHeight, nodes);
	int parentOffsetX = 0, parentOffsetY = 0;
	offsetFromAncestorToNode(containing, parent, nodes, &parentOffsetX, &parentOffsetY);
	// A vertical flow left the static position of a box it could not place.
	const bool staticPlaced = layoutState(node).static_block_axis == kVerticalFlowStatic;
	if (!staticPlaced && !hasPositionOffsetValue<3>(absolute) && !hasPositionOffsetValue<1>(absolute))
		absolute.layout.x = LayoutEngine::alignedAbsoluteOffset(nodes[parent], absolute, true, &containingNode, areaX - parentOffsetX, areaWidth);
	if (!staticPlaced && !hasPositionOffsetValue<0>(absolute) && !hasPositionOffsetValue<2>(absolute)) {
		absolute.layout.y = LayoutEngine::alignedAbsoluteOffset(nodes[parent], absolute, false, &containingNode, areaY - parentOffsetY, areaHeight);
		// With both insets auto a stretched box fills from its static position
		// to the containing block's end edge (CSS Position 3, 3.5.1).
		if (absolute.computedStyle().height_expression == kSizeStretch && !hasExplicitHeight(absolute)) {
			const int height = clampLayoutSize(absolute, std::max(0, areaY + areaHeight - (absolute.layout.y + parentOffsetY) - absolute.computedStyle().margin[2]), false);
			if (absolute.layout.height != height) {
				absolute.layout.height = clampLayoutExtent(height);
				LayoutEngine::instance().repositionChildren(node);
			}
		}
	}

	int containingX = absolute.layout.x + parentOffsetX, offset = 0;
	if (hasPositionOffsetValue<3>(absolute) && hasPositionOffsetValue<1>(absolute) &&
	    insetAlignedOffset(containingNode, absolute, true, areaWidth, resolvedPositionOffsetForBasis<3>(absolute, areaWidth),
	                       resolvedPositionOffsetForBasis<1>(absolute, areaWidth), offset))
		containingX = areaX + offset;
	else if (hasPositionOffsetValue<3>(absolute))
		containingX = areaX + resolvedPositionOffsetForBasis<3>(absolute, areaWidth) + absolute.computedStyle().margin[3];
	else if (hasPositionOffsetValue<1>(absolute))
		containingX = areaX + areaWidth - absolute.layout.width -
		              resolvedPositionOffsetForBasis<1>(absolute, areaWidth) - absolute.computedStyle().margin[1];

	int containingY = absolute.layout.y + parentOffsetY;
	if (hasPositionOffsetValue<0>(absolute) && hasPositionOffsetValue<2>(absolute) &&
	    insetAlignedOffset(containingNode, absolute, false, areaHeight, resolvedPositionOffsetForBasis<0>(absolute, areaHeight),
	                       resolvedPositionOffsetForBasis<2>(absolute, areaHeight), offset))
		containingY = areaY + offset;
	else if (hasPositionOffsetValue<0>(absolute))
		containingY = areaY + resolvedPositionOffsetForBasis<0>(absolute, areaHeight) + absolute.computedStyle().margin[0];
	else if (hasPositionOffsetValue<2>(absolute))
		containingY = areaY + areaHeight - absolute.layout.height -
		              resolvedPositionOffsetForBasis<2>(absolute, areaHeight) - absolute.computedStyle().margin[2];

	absolute.layout.x = containingX - parentOffsetX;
	absolute.layout.y = containingY - parentOffsetY;
}

void resolvePositionedDescendants(int node, int root, Node *nodes)
{
	for (int child = nodes[node].first_child; child >= 0; child = nodes[child].next_sibling) {
		if (isLayoutExcluded(nodes[child])) continue;
		if (isOutOfFlowPosition(nodes[child].computedStyle().position) && layoutState(child).static_block_axis != kVerticalFlowPlaced)
			positionAbsoluteNodeInContainingBlock(child, containingBlockForAbsoluteNode(child, root, nodes), nodes);
		resolvePositionedDescendants(child, root, nodes);
	}
}

void resolveAbsoluteContainingBlocks(int root)
{
	resolvePositionedDescendants(root, root, Tree::instance().nodes());
}

#if GEA_CSS_WRITING_MODE
// The physical side each logical side (top, right, bottom, left) reads in the
// frame of a vertical-lr (1) or vertical-rl (2) flow: the block axis starts at
// the left or right edge, and the line-left edge is on top.
constexpr int kVerticalFlowSide[3][4] = {{0, 1, 2, 3}, {3, 2, 1, 0}, {1, 2, 3, 0}};

// Writes a style field this build keeps; one it folded to a constant stays.
template <class Field, class Value>
void assignStyleField(Field &field, Value value)
{
	if constexpr (!std::is_const_v<Field>) field = static_cast<Field>(value);
}

template <class A, class B>
void swapStyleFields(A &a, B &b)
{
	const auto first = a, second = b;
	assignStyleField(a, second);
	assignStyleField(b, first);
}

template <class Sides>
void rotateStyleSides(Sides &sides, const int *from)
{
	const int values[4] = {sides[0], sides[1], sides[2], sides[3]};
	for (int i = 0; i < 4; ++i) assignStyleField(sides[i], values[from[i]]);
}

[[maybe_unused]] void rotateRareStyle(RareStyle &rare, const int *from)
{
	rotateStyleSides(rare.border_side_width, from);
	rotateStyleSides(rare.margin_expression, from);
	rotateStyleSides(rare.padding_expression, from);
	float ratio = 0;
	const int bits = rare.aspect_ratio;
	std::memcpy(&ratio, &bits, sizeof(ratio));
	if (ratio != 0 && std::isfinite(ratio)) {
		ratio = 1 / ratio;
		int inverse = 0;
		std::memcpy(&inverse, &ratio, sizeof(inverse));
		assignStyleField(rare.aspect_ratio, inverse);
	}
}

[[maybe_unused]] bool rareStyleHasAxes(const RareStyle &rare)
{
	for (int side = 0; side < 4; ++side)
		if (rare.border_side_width[side] || rare.margin_expression[side] >= 0 || rare.padding_expression[side] >= 0) return true;
	return rare.aspect_ratio != 0;
}

// Rotates a style into the logical frame of a vertical flow: sizes swap axes,
// box sides and insets move round, and the root reads as horizontal-tb so
// its subtree inherits that. Returns the rare-style entry a rotated copy
// needed, or -1.
int16_t rotateVerticalStyle(ComputedStyle &s, int mode, bool root)
{
	const int *from = kVerticalFlowSide[mode];
	swapStyleFields(s.width, s.height);
	swapStyleFields(s.width_percent, s.height_percent);
	swapStyleFields(s.min_width, s.min_height);
	swapStyleFields(s.max_width, s.max_height);
	swapStyleFields(s.width_expression, s.height_expression);
	swapStyleFields(s.overflow_x, s.overflow_y);
	rotateStyleSides(s.margin, from);
	rotateStyleSides(s.padding, from);
#if GEA_CSS_POSITION_PX_ALL
	rotateStyleSides(s.pos_offsets, from);
#else
	const int px[4] = {s.pos_top, s.pos_right, s.pos_bottom, s.pos_left};
	assignStyleField(s.pos_top, px[from[0]]);
	assignStyleField(s.pos_right, px[from[1]]);
	assignStyleField(s.pos_bottom, px[from[2]]);
	assignStyleField(s.pos_left, px[from[3]]);
#endif
#if GEA_CSS_POSITION_PERCENT_ALL
	rotateStyleSides(s.pos_offset_percent, from);
#else
	const int percent[4] = {s.pos_percent_top, s.pos_percent_right, s.pos_percent_bottom, s.pos_percent_left};
	assignStyleField(s.pos_percent_top, percent[from[0]]);
	assignStyleField(s.pos_percent_right, percent[from[1]]);
	assignStyleField(s.pos_percent_bottom, percent[from[2]]);
	assignStyleField(s.pos_percent_left, percent[from[3]]);
#endif
	int autoSides = 0;
	for (int side = 0; side < 4; ++side)
		if (s.margin_auto & (1 << from[side])) autoSides |= 1 << side;
	assignStyleField(s.margin_auto, autoSides | (s.margin_auto & ~15));
	s.writing_mode = root ? 0 : -1;
#if GEA_CSS_RARE_STYLE && GEA_EMBEDDED_RARE_STYLE_INLINE
	rotateRareStyle(s.rare, from);
#elif GEA_CSS_RARE_STYLE
	if (s.rare_style >= 0 && rareStyleHasAxes(rstyle(s))) {
		const RareStyle rare = rstyle(s);
		s.rare_style = -1;
		RareStyle &rotated = rstyleMut(s);
		rotated = rare;
		rotateRareStyle(rotated, from);
		return s.rare_style;
	}
#endif
	return -1;
}

// Logical boxes from physical ones, children before their parents.
void verticalFlowToLogical(Node *nodes, int parent, int mode)
{
	for (int c = nodes[parent].first_child; c >= 0; c = nodes[c].next_sibling) {
		verticalFlowToLogical(nodes, c, mode);
		LayoutBox &box = nodes[c].layout;
		const int x = box.x, y = box.y, width = box.width, height = box.height;
		box.width = clampLayoutExtent(height);
		box.height = clampLayoutExtent(width);
		box.x = clampInt16(y);
		box.y = clampInt16(mode == 1 ? x : nodes[parent].layout.width - x - width);
#if GEA_CSS_SCROLLING
		std::swap(box.scroll_content_width, box.scroll_content_height);
		std::swap(box.scroll_x, box.scroll_y);
#endif
	}
}

// Physical boxes from logical ones, parents before their children: a
// vertical-rl box measures its block offset from its parent's right edge.
void verticalFlowToPhysical(Node *nodes, int parent, int mode)
{
	auto &engine = LayoutEngine::instance();
	for (int c = nodes[parent].first_child; c >= 0; c = nodes[c].next_sibling) {
		Node &node = nodes[c];
		LayoutBox &box = node.layout;
		const int x = box.x, y = box.y, width = box.width, height = box.height;
		box.width = clampLayoutExtent(height);
		box.height = clampLayoutExtent(width);
		box.y = clampInt16(x);
		box.x = clampInt16(mode == 1 ? y : nodes[parent].layout.width - y - height);
#if GEA_CSS_SCROLLING
		std::swap(box.scroll_content_width, box.scroll_content_height);
		std::swap(box.scroll_x, box.scroll_y);
#endif
		node.render.vertical_flow = static_cast<uint8_t>(mode);
		if (NodeRareData *rare = rareDataFor(c)) {
			for (InlinePart &part : rare->inlineParts) {
				const int px = part.x, py = part.y, pw = part.width, ph = part.height;
				part.width = clampInt16(ph);
				part.height = clampInt16(pw);
				part.y = clampInt16(px);
				part.x = clampInt16(mode == 1 ? py : box.width - py - ph);
				int sides = 0;
				for (int side = 0; side < 4; ++side)
					if (part.sides & (1 << side)) sides |= 1 << kVerticalFlowSide[mode][side];
				part.sides = static_cast<std::uint8_t>(sides | (part.sides & ~15));
			}
		}
		// Its memo holds logical sizes; the next layout starts over.
		engine.invalidateMemo(c);
		verticalFlowToPhysical(nodes, c, mode);
	}
}

int VerticalFlow::modeFor(const Node *nodes, int id)
{
	if (gVerticalFlowRoot >= 0) return 0;
	const Node &node = nodes[id];
	const ComputedStyle &style = node.computedStyle();
	if (node.type != NodeType::View || style.display != kDisplayBlock || style.flex_direction_explicit || clampsLines(node)) return 0;
	const int mode = writingMode(node);
	if (mode != 1 && mode != 2) return 0;
	bool content = isMulticolContainer(node);
	if (!content)
		visitFormattingChildren(nodes, id, [&](int c) {
			const Node &child = nodes[c];
			if (!content && !isDisplayNone(child.computedStyle()) && !isOutOfFlowPosition(child.computedStyle().position) &&
			    !suppressAnonymousWhitespace(nodes, child.parent, c) && LayoutEngine::isInlineLevelNode(child)) content = true;
		});
	if (!content) return 0;
	auto uniform = [&](auto &&self, int parent) -> bool {
		for (int c = nodes[parent].first_child; c >= 0; c = nodes[c].next_sibling) {
			const Node &child = nodes[c];
			const int own = child.computedStyle().writing_mode;
			if ((child.type != NodeType::View && child.type != NodeType::Text) || (own >= 0 && own != mode) ||
			    std::strcmp(tagFromId(child.tag_id), "input") == 0 || !self(self, c)) return false;
		}
		return true;
	};
	return uniform(uniform, id) ? mode : 0;
}

VerticalFlow::VerticalFlow(int root, int mode) : root_(root), mode_(mode)
{
	Node *nodes = Tree::instance().nodes();
	saved_.clear();
	placed_.clear();
	verticalFlowToLogical(nodes, root, mode);
	enter(nodes, root);
	LayoutBox &box = nodes[root].layout;
	std::swap(box.width, box.height);
#if GEA_CSS_SCROLLING
	std::swap(box.scroll_content_width, box.scroll_content_height);
	std::swap(box.scroll_x, box.scroll_y);
#endif
	// The parent measured or based this box on physical axes.
	for (auto *scope = gIntrinsicSizeScope; scope; scope = scope->previous)
		if (&scope->node == &nodes[root]) scope->horizontal = !scope->horizontal;
	for (auto *scope = gFlexBasisScope; scope; scope = scope->previous)
		if (&scope->node == &nodes[root]) scope->horizontal = !scope->horizontal;
	gVerticalFlowRoot = root;
}

void VerticalFlow::enter(Node *nodes, int id)
{
	const ComputedStyle original = nodes[id].computedStyle();
	ComputedStyle rotated = original;
	const int16_t rare = rotateVerticalStyle(rotated, mode_, id == root_);
	saved_.push_back({id, original, rare});
	nodes[id].mutableStyle() = rotated;
	for (int c = nodes[id].first_child; c >= 0; c = nodes[c].next_sibling) enter(nodes, c);
}

void VerticalFlow::finish()
{
	Node *nodes = Tree::instance().nodes();
	// An out-of-flow box whose containing block is in the flow takes its place
	// against it here, in the logical frame; the global pass then skips it.
	auto inFlow = [&](int id) {
		while (id >= 0 && id != root_) id = nodes[id].parent;
		return id == root_;
	};
	auto place = [&](auto &&self, int parent) -> void {
		for (int c = nodes[parent].first_child; c >= 0; c = nodes[c].next_sibling) {
			if (isDisplayNone(nodes[c].computedStyle())) continue;
			if (isOutOfFlowPosition(nodes[c].computedStyle().position)) {
				const int containing = containingBlockForAbsoluteNode(c, -1, nodes);
				if (containing >= 0 && inFlow(containing)) {
					positionAbsoluteNodeInContainingBlock(c, containing, nodes);
					placed_.push_back(c);
				}
			}
			self(self, c);
		}
	};
	place(place, root_);
	gVerticalFlowRoot = -1;
	for (auto *scope = gIntrinsicSizeScope; scope; scope = scope->previous)
		if (&scope->node == &nodes[root_]) scope->horizontal = !scope->horizontal;
	for (auto *scope = gFlexBasisScope; scope; scope = scope->previous)
		if (&scope->node == &nodes[root_]) scope->horizontal = !scope->horizontal;
	for (auto it = saved_.rbegin(); it != saved_.rend(); ++it) {
		nodes[it->id].mutableStyle() = it->style;
		releaseRareStyle(it->rotatedRare);
		nodes[it->id].internComputedStyle();
	}
	LayoutBox &box = nodes[root_].layout;
	std::swap(box.width, box.height);
#if GEA_CSS_SCROLLING
	std::swap(box.scroll_content_width, box.scroll_content_height);
	std::swap(box.scroll_x, box.scroll_y);
#endif
	nodes[root_].render.vertical_flow = static_cast<uint8_t>(mode_);
	verticalFlowToPhysical(nodes, root_, mode_);
	auto mark = [&](auto &&self, int parent) -> void {
		for (int c = nodes[parent].first_child; c >= 0; c = nodes[c].next_sibling) {
			if (isOutOfFlowPosition(nodes[c].computedStyle().position))
				layoutState(c).static_block_axis = std::find(placed_.begin(), placed_.end(), c) != placed_.end() ? kVerticalFlowPlaced : kVerticalFlowStatic;
			self(self, c);
		}
	};
	mark(mark, root_);
}
#endif

// The offset relative positioning added to a box's place in the flow (CSS 2.2
// 9.4.3). The boxes inside it move with it, an out-of-flow box at its static
// position too, so that position is found from the flow without it.
int relativeShift(const Node &node, bool horizontal)
{
	if (node.computedStyle().position != 2 || node.parent < 0) return 0;
	const Node &parent = Tree::instance().nodes()[node.parent];
	const Node &basisBox = isDisplayGrid(parent.computedStyle()) ? node : parent;
	const int basis = horizontal ? basisBox.layout.width : basisBox.layout.height;
	if (horizontal)
		return hasPositionOffsetValue<3>(node) ? resolvedPositionOffsetForBasis<3>(node, basis)
		     : hasPositionOffsetValue<1>(node) ? -resolvedPositionOffsetForBasis<1>(node, basis) : 0;
	return hasPositionOffsetValue<0>(node) ? resolvedPositionOffsetForBasis<0>(node, basis)
	     : hasPositionOffsetValue<2>(node) ? -resolvedPositionOffsetForBasis<2>(node, basis) : 0;
}

}  // namespace

LayoutEngine &LayoutEngine::instance()
{
	static LayoutEngine engine;
	return engine;
}

int LayoutEngine::fixedContainingBlock(const Node &node)
{
	const Node *nodes = Tree::instance().nodes();
	for (int id = node.parent; id >= 0; id = nodes[id].parent) {
		if (establishesTransformContainingBlock(nodes[id])) return id;
	}
	return -1;
}

bool LayoutEngine::isViewportFixed(const Node &node)
{
	return !isLayoutExcluded(node) && node.computedStyle().position == kPositionFixed && fixedContainingBlock(node) < 0;
}

bool LayoutEngine::containsViewportFixed(int node)
{
	if (!treeState().fixedPositionUsed) return false;
	const Node *nodes = Tree::instance().nodes();
	if (isLayoutExcluded(nodes[node])) return false;
	if (isViewportFixed(nodes[node])) return true;
	for (int child = nodes[node].first_child; child >= 0; child = nodes[child].next_sibling)
		if (containsViewportFixed(child)) return true;
	return false;
}

void LayoutEngine::absoluteContainingArea(const Node &parent, const Node &child, int &x, int &y, int &width, int &height)
{
	x = y = 0;
	width = parent.layout.width; height = parent.layout.height;
	if (isDocumentCanvasRoot(parent) && !establishesAbsoluteContainingBlock(parent)) {
		// The initial containing block is viewport-sized, even when the HTML
		// element has an auto height, margins, or an explicit smaller size.
		x = -parent.layout.x; y = -parent.layout.y;
		const auto &persistent = layoutState(static_cast<int>(&parent - Tree::instance().nodes()));
		width = persistent.memo_avail_w; height = persistent.memo_avail_h;
		return;
	}
	if (establishesAbsoluteContainingBlock(parent) || child.computedStyle().position == kPositionFixed) {
		// Insets and percentages reference the padding box, excluding borders.
		x = boxInset(parent.computedStyle(), 3) - parent.computedStyle().padding[3];
		y = boxInset(parent.computedStyle(), 0) - parent.computedStyle().padding[0];
		width = std::max(0, width - x - boxInset(parent.computedStyle(), 1) + parent.computedStyle().padding[1]);
		height = std::max(0, height - y - boxInset(parent.computedStyle(), 2) + parent.computedStyle().padding[2]);
	}
	absoluteGridArea(parent, child, x, y, width, height);
}

bool LayoutEngine::absoluteGridArea(const Node &parent, const Node &child, int &x, int &y, int &width, int &height)
{
#if GEA_CSS_GRID
	if (!isDisplayGrid(parent.computedStyle())) return false;
	if (child.computedStyle().position == kPositionFixed) {
		if (fixedContainingBlock(child) != &parent - Tree::instance().nodes()) return false;
	} else if (!establishesAbsoluteContainingBlock(parent)) return false;
	const auto *rare = rareDataFor(static_cast<int>(&parent - Tree::instance().nodes()));
	const GridTrackLayout *tracks = rare ? rare->gridLayout.get() : nullptr;
	const bool vertical = writingMode(parent) != 0;
	for (bool columns : {true, false}) {
		const bool horizontal = columns != vertical;
		const int explicitCount = columns ? rstyle(parent.computedStyle()).grid_column_count : rstyle(parent.computedStyle()).grid_row_count;
		const auto &lines = rstyle(child.computedStyle()).grid_line;
		const std::vector<int> *starts = tracks ? (columns ? &tracks->columnStart : &tracks->rowStart) : nullptr;
		const std::vector<int> *ends = tracks ? (columns ? &tracks->columnEnd : &tracks->rowEnd) : nullptr;
		const int origin = tracks ? (columns ? tracks->columnOrigin : tracks->rowOrigin) : 0;
		const int count = starts ? static_cast<int>(starts->size()) : 0;
		auto existing = [origin, count](int line) { return line != kUnset && line + origin >= 0 && line + origin <= count; };
		// Invalid absolute line references become auto before a dependent span
		// is resolved; otherwise an absent end line could invent a start line.
		auto validLine = [&](int value) {
			if (!value || value >= kGridLineSpan) return value;
			const int index = value > 0 ? value - 1 : explicitCount + 1 + value;
			return existing(index) ? value : 0;
		};
		auto placement = gridAxisPlacement(validLine(lines[columns ? 1 : 0]), validLine(lines[columns ? 3 : 2]), explicitCount, true);
		const bool hasStart = existing(placement.start), hasEnd = existing(placement.end);
		const int available = (horizontal ? parent.layout.width : parent.layout.height) - boxInsets(parent.computedStyle(), horizontal);
		int beforeSide = horizontal ? 3 : 0, afterSide = horizontal ? 1 : 2;
		if (gridAxisReversed(parent, horizontal)) std::swap(beforeSide, afterSide);
		int start = -parent.computedStyle().padding[beforeSide], end = available + parent.computedStyle().padding[afterSide];
		if (hasStart) {
			const int index = placement.start + origin;
			start = count == 0 ? 0 : index == count ? ends->back() : (*starts)[index];
		}
		if (hasEnd) {
			const int index = placement.end + origin;
			end = count == 0 ? 0 : index == 0 ? starts->front() : (*ends)[index - 1];
		}
		gridPhysicalRange(parent, columns, start, std::max(start, end), horizontal ? x : y, horizontal ? width : height);
	}
	return true;
#else
	(void)parent;
	(void)child;
	(void)x;
	(void)y;
	(void)width;
	(void)height;
	return false;
#endif
}

int LayoutEngine::alignedAbsoluteOffset(const Node &parent, const Node &childNode, bool horizontal,
                                        const Node *containing, int containingStart, int containingSize)
{
	const Node *treeNodes = Tree::instance().nodes();
	const int childId = static_cast<int>(&childNode - treeNodes);
	if (const auto *rare = rareDataFor(childId); rare && rare->inlineStaticPosition.valid) {
		const auto &position = rare->inlineStaticPosition;
		// A block-level box that a line placed stands where the block it would be
		// starts: at the next line box when content precedes it on its line
		// (CSS 2.2 10.3.7).
		const bool nextLine = blockLevelView(childNode) && position.afterContent && writingMode(parent) == 0;
		// A box inside a split inline wrapper was placed by an ancestor's lines;
		// the wrappers in between may have moved to their fragment rectangles.
		// A relatively positioned one takes the box along.
		int dx = 0, dy = 0, cursor = static_cast<int>(&parent - treeNodes);
		for (; cursor >= 0 && cursor != position.flowNode; cursor = treeNodes[cursor].parent) {
			dx += treeNodes[cursor].layout.x - relativeShift(treeNodes[cursor], true);
			dy += treeNodes[cursor].layout.y - relativeShift(treeNodes[cursor], false);
		}
		if (cursor < 0) dx = dy = 0;
		if (horizontal) {
			int x = position.x - dx;
			bool anchorRight = position.anchorRight;
			if (position.continuationLine || nextLine) {
				// Resolve fragmented inline origins here, after ancestor layout has
				// finalized their first-fragment x positions. A new line starts at
				// the nearest formatting block's content edge, not at the inline
				// parent's first-fragment padding edge.
				int inlineOffset = 0;
				int cursor = static_cast<int>(&parent - treeNodes);
				while (cursor >= 0 && isCssInlineLevelBox(treeNodes[cursor])) {
					inlineOffset += treeNodes[cursor].layout.x - relativeShift(treeNodes[cursor], true);
					cursor = treeNodes[cursor].parent;
				}
				const int origin = cursor >= 0 ? boxInset(treeNodes[cursor].computedStyle(), 3) - inlineOffset : 0;
				x = (nextLine ? 0 : position.x) + origin;
				// The block that box would be starts on its block's inline-start
				// edge, the right one in a right-to-left block (CSS 2.2 10.3.7).
				if (nextLine && cursor >= 0 && rightToLeft(treeNodes[cursor])) {
					x = treeNodes[cursor].layout.width - boxInset(treeNodes[cursor].computedStyle(), 1) - inlineOffset;
					anchorRight = true;
				}
			}
			// The static-position rectangle has no inline size, so an explicit
			// justify-self centers or ends the margin box on it.
			const int justify = rstyle(childNode.computedStyle()).justify_self;
			const int free = -(childNode.layout.width + childNode.computedStyle().margin[1] + childNode.computedStyle().margin[3]);
			const int used = justify > 0 && writingMode(parent) == 0 ? usedGridAlignment(parent, childNode, justify, free, true, true)
			                 : anchorRight ? 2 : 6;
			return x + childNode.computedStyle().margin[3] + (used == 1 ? roundedHalf(free) : used == 2 ? free : 0);
		}
		// The static-position rectangle spans the line box's block extent, so an
		// explicit align-self aligns within it (CSS Position 3, 4.1).
		int y = position.y - dy + (nextLine ? position.lineHeight : 0) + childNode.computedStyle().margin[0];
		const int align = childNode.computedStyle().align_self;
		if (align >= 0 && writingMode(parent) == 0) {
			const int free = position.lineHeight - childNode.layout.height -
			                 childNode.computedStyle().margin[0] - childNode.computedStyle().margin[2];
			const int used = usedGridAlignment(parent, childNode, align, free, false, true);
			if (used == 1) y += roundedHalf(free);
			else if (used == 2) y += free;
		}
		return y;
	}
	const auto &persistent = layoutState(childId);
	if (parent.computedStyle().display == kDisplayBlock && !parent.computedStyle().flex_direction_explicit &&
	    persistent.static_block_axis == (horizontal ? 2 : 1)) {
		// A block-level static-position rectangle has no block size: the margin
		// box starts at it, or with an explicit align-self centers or ends on it
		// (CSS Align 3). A reversed block axis (vertical-rl) starts on the right.
		const bool reversed = horizontal && gridAxisReversed(parent, true);
		const int free = -((horizontal ? childNode.layout.width : childNode.layout.height) +
		    childNode.computedStyle().margin[horizontal ? 3 : 0] + childNode.computedStyle().margin[horizontal ? 1 : 2]);
		const int align = childNode.computedStyle().align_self;
		const int used = align >= 0 ? usedGridAlignment(parent, childNode, align, free, horizontal, true) : reversed ? 2 : 6;
		return persistent.static_block_start + childNode.computedStyle().margin[horizontal ? 3 : 0] +
		    (used == 1 ? roundedHalf(free) : used == 2 ? free : 0);
	}
	// In block layout the hypothetical box starts at the parent's inline
	// content edge. RTL anchors its inline-end margin edge, even when the absolute
	// box is wider than its static-position parent. Its actual containing
	// block can be an entirely different ancestor.
	if (horizontal == (writingMode(parent) == 0) && parent.computedStyle().display == kDisplayBlock &&
	    (!isInlineLevelNode(parent) || isAtomicInline(parent.computedStyle()) || isOutOfFlowPosition(parent.computedStyle().position)) &&
	    !parent.computedStyle().flex_direction_explicit) {
		// An explicit justify-self aligns the margin box in the parent's content
		// box, the static-position rectangle's inline extent; auto takes the
		// parent's justify-items, as a block-level box would in flow (CSS Align
		// 3, 6.1). align-items does not reach block-level boxes, so it does not
		// reach the block axis here either.
		const int self = (GEA_CSS_JUSTIFY_SELF ? rstyle(childNode.computedStyle()).justify_self : -1);
		const int justify = self >= 0 ? self : parent.computedStyle().justify_items;
		if (justify > 0) {
			const int free = (horizontal ? parent.layout.width : parent.layout.height) - boxInsets(parent.computedStyle(), horizontal) -
			    (horizontal ? childNode.layout.width : childNode.layout.height) -
			    childNode.computedStyle().margin[horizontal ? 3 : 0] - childNode.computedStyle().margin[horizontal ? 1 : 2];
			const int used = usedGridAlignment(parent, childNode, justify, free, horizontal, true);
			return boxInset(parent.computedStyle(), horizontal ? 3 : 0) + childNode.computedStyle().margin[horizontal ? 3 : 0] +
			    (used == 1 ? roundedHalf(free) : used == 2 ? free : 0);
		}
		return rightToLeft(parent)
		    ? (horizontal ? parent.layout.width : parent.layout.height) - boxInset(parent.computedStyle(), horizontal ? 1 : 2) -
		        (horizontal ? childNode.layout.width : childNode.layout.height) - childNode.computedStyle().margin[horizontal ? 1 : 2]
		    : boxInset(parent.computedStyle(), horizontal ? 3 : 0) + childNode.computedStyle().margin[horizontal ? 3 : 0];
	}
	const bool grid = isDisplayGrid(parent.computedStyle()), flex = parent.computedStyle().display == kDisplayFlex;
	const bool row = flex ? flexRowDirection(parent.computedStyle()) != (writingMode(parent) != 0) : usesRowLayout(parent.computedStyle());
	const int crossAlign = childNode.computedStyle().align_self >= 0 ? childNode.computedStyle().align_self : parent.computedStyle().align_items;
	const int inlineAlign = (GEA_CSS_JUSTIFY_SELF ? rstyle(childNode.computedStyle()).justify_self : -1) >= 0 ? (GEA_CSS_JUSTIFY_SELF ? rstyle(childNode.computedStyle()).justify_self : -1) : parent.computedStyle().justify_items;
	int align = grid
		? (horizontal == (writingMode(parent) == 0) ? inlineAlign : crossAlign)
		: (horizontal ? (row ? parent.computedStyle().justify_content : crossAlign)
		              : (row ? crossAlign : parent.computedStyle().justify_content));
	if (flex && horizontal == row && isDistributedAlignment(align)) {
		// Static position lays out the absolute box as the sole hypothetical
		// flex item: between falls back to flex-start, around/evenly to center.
		// This static center anchor remains centered even when it overflows.
		align = ((align & 15) == 3 ? 6 : 1) | kAlignUnsafe;
	}
	// A grid supplies its content box when the containing block is outside
	// it; when it is the containing block, grid placement supplies the area.
	int inset = grid || flex ? boxInset(parent.computedStyle(), horizontal ? 3 : 0) : 0;
	int parentSize = (horizontal ? parent.layout.width : parent.layout.height) -
	                       (grid || flex ? boxInsets(parent.computedStyle(), horizontal) : 0);
	int areaX, areaY, areaWidth, areaHeight;
	if (absoluteGridArea(parent, childNode, areaX, areaY, areaWidth, areaHeight)) {
		inset = horizontal ? areaX : areaY;
		parentSize = horizontal ? areaWidth : areaHeight;
	}
	const int childSize = horizontal ? childNode.layout.width : childNode.layout.height;
	const int beforeMargin = horizontal ? childNode.computedStyle().margin[3] : childNode.computedStyle().margin[0];
	const int afterMargin = horizontal ? childNode.computedStyle().margin[1] : childNode.computedStyle().margin[2];
	int available = parentSize;
	if (available < 0) available = 0;
	const int occupied = childSize + beforeMargin + afterMargin;
	int free = available - occupied;
	const bool baseline = (align & 15) == 5 || (align & 15) == kAlignLastBaseline;
	// Baseline static positions already use their specified fallback edge
	// without overflow safety; do not turn that fallback into safe alignment.
	const bool resolveInsets = containing && (grid || flex) && (align & 15) != 0 && !baseline;
	const int pointAlignment = resolveInsets ? (align & ~kAlignSafe) | kAlignUnsafe : align;
	if (!grid && !flex && !baseline && free < 0 && !(align & (kAlignSafe | kAlignUnsafe))) free = 0;
	const int self = physicalSelfAlignment(parent, childNode, pointAlignment, free, horizontal);
	int used = grid || flex ? usedGridAlignment(parent, childNode, pointAlignment, free, horizontal, true)
	    : self >= 0 ? self : baseline ? baselineFallbackAlignment(parent, childNode, pointAlignment, free, horizontal, true)
	                                  : usedAlignment(pointAlignment, free);
	const int keyword = align & 15;
	if (flex && horizontal == row && parent.computedStyle().flex_direction_explicit && parent.computedStyle().flex_direction >= 2 &&
	    (keyword == 0 || keyword == 2 || keyword == 6)) used = used == 2 ? 6 : 2;
	int position = inset + beforeMargin;
	if (used == 1) position += free / 2;
	else if (used == 2) position += free;
	if (resolveInsets) {
		// CSS Position 3.5.1 resolves the automatic inset(s) from the static
		// alignment point before overflow safety uses the available rectangle.
		const int containingEnd = containingStart + containingSize;
		int start = used == 2 ? containingStart : inset;
		int end = used == 2 ? inset + available : containingEnd;
		if (used == 1) {
			const int centerTwice = 2 * inset + available;
			const int startDistanceTwice = centerTwice - 2 * containingStart;
			const int endDistanceTwice = 2 * containingEnd - centerTwice;
			if (startDistanceTwice <= endDistanceTwice) {
				start = containingStart; end = start + std::abs(startDistanceTwice);
			} else {
				end = containingEnd; start = end - std::abs(endDistanceTwice);
			}
		}
		const bool reversed = gridAxisReversed(parent, horizontal);
		if (end < start) { if (reversed) start = end; else end = start; }
		const int remaining = end - start - occupied;
		if ((align & kAlignSafe) && remaining < 0) {
			position = reversed ? end - childSize - afterMargin : start + beforeMargin;
		} else if (flex && !(align & (kAlignSafe | kAlignUnsafe)) && remaining < 0) {
			const int limitStart = std::min(start, containingStart), limitEnd = std::max(end, containingEnd);
			if (occupied > limitEnd - limitStart)
				position = reversed ? limitEnd - childSize - afterMargin : limitStart + beforeMargin;
			else position = std::clamp(position, limitStart + beforeMargin, limitEnd - childSize - afterMargin);
		}
		// Unqualified grid self-alignment keeps the unsafe fallback used by browsers
		// and CSS Align's allowance for engines without smart overflow safety.
		// Applying a partial default-safety rule here changes ordinary grid
		// center/end alignment, even when no safe keyword was specified.
	}
	if (containing && flex && horizontal == row && keyword == 0 && !(align & (kAlignSafe | kAlignUnsafe))) {
		// The hypothetical single flex item can overflow its main-axis start
		// when that axis runs opposite to the actual containing block. Default
		// alignment keeps its start side reachable in the containing block.
		if (gridAxisReversed(*containing, horizontal))
			position = std::min(position, containingStart + containingSize - childSize - afterMargin);
		else position = std::max(position, containingStart + beforeMargin);
	}
	return position;
}

bool LayoutEngine::isInlineLevelNode(const Node &n)
{
	if (n.computedStyle().display == kDisplayNone) return false;
	if (isAtomicInline(n.computedStyle())) return true;
	if (n.computedStyle().display == kDisplayFlex || n.computedStyle().display == kDisplayGrid) return false;
	// An explicit `display:block` makes even an inline-level tag (a <span>) — or a
	// Text/Image node — a BLOCK-LEVEL box, so it stacks vertically among siblings
	// instead of flowing into an inline row. Browsers do this; gea must too (e.g.
	// the weather city list's .city-name/.city-detail spans set display:block to
	// stack the name over the region). Without an explicit display, fall back to
	// the tag's intrinsic inline-ness.
	if (n.computedStyle().display == kDisplayBlock && n.computedStyle().display_explicit && !isInlineBoxDisplay(n.computedStyle())) return false;
	// In Gea's native layout model, vertical margins on inline-level wrappers are
	// used as an authoring signal that the wrapper occupies its own line. Keep
	// default spans inline, but do not merge title/score spans with margin-bottom
	// into one row.
	if (n.computedStyle().margin[0] != 0 || n.computedStyle().margin[2] != 0) return false;
	if (n.type == NodeType::Text || n.type == NodeType::Image) return true;
	if (!inlineBoxView(n)) return false;
	// A decorated inline box holding an in-flow block is split around it
	// (splitDecoratedInline, CSS 2.2 9.2.1.1): its fragments and the block
	// stack in the parent, which places the box as a block-level one. A plain
	// wrapper is flattened into its parent instead (splitInlineWrapper).
	if (!emptyInlineBox(n) && !n.computedStyle().float_side && !isOutOfFlowPosition(n.computedStyle().position)) {
		const Node *nodes = Tree::instance().nodes();
		for (int c = n.first_child; c >= 0; c = nodes[c].next_sibling) {
			const Node &child = nodes[c];
			if (!isDisplayNone(child.computedStyle()) && !isOutOfFlowPosition(child.computedStyle().position) && !child.computedStyle().float_side &&
			    blockLevelView(child)) return false;
		}
	}
	return true;
}

// Mirror of startsFormattingLine: walk forward through siblings and inline
// ancestors to the next content that shares or closes this line box.
bool LayoutEngine::multicolContainer(const Node &node)
{
	return isMulticolContainer(node);
}

bool LayoutEngine::rightToLeftDirection(const Node &node)
{
	return rightToLeft(node);
}

namespace {

// The block whose line boxes a run's start and end align to: its direction
// decides, not that of an inline box around the run (CSS Text 3, 7.1). Out of
// line, so physicalTextAlign keeps its few registers.
__attribute__((noinline)) const Node &lineBlock(const Node &node)
{
	const Node *nodes = Tree::instance().nodes();
	const Node *block = &node;
	while (block->parent >= 0 && (block->type == NodeType::Text ||
	       (inlineBoxView(*block) && !isAtomicInline(block->computedStyle()) &&
	        !isOutOfFlowPosition(block->computedStyle().position) && !block->computedStyle().float_side)))
		block = &nodes[block->parent];
	return *block;
}

}  // namespace

int LayoutEngine::physicalTextAlign(const Node &node)
{
	// Without an rtl node every block is ltr, so the walk is skipped (rightToLeft).
	switch (node.computedStyle().text_align) {
	case 1: return 1;
	case 2: return 2;
	case 3: return 0;
	case 4: return treeState().rtlSeen && rightToLeft(lineBlock(node)) ? 0 : 2;
	default: return treeState().rtlSeen && rightToLeft(lineBlock(node)) ? 2 : 0;
	}
}

bool LayoutEngine::endsFormattingLine(int id)
{
	const Node *nodes = Tree::instance().nodes();
	while (isCssInlineLevelBox(nodes[id]) && isInlineLevelNode(nodes[id])) {
		for (int sibling = nodes[id].next_sibling; sibling >= 0; sibling = nodes[sibling].next_sibling) {
			const Node &next = nodes[sibling];
			if (isDisplayNone(next.computedStyle()) || isOutOfFlowPosition(next.computedStyle().position) || next.computedStyle().float_side)
				continue;
			if (isAnonymousTextNode(next) &&
			    (next.computedStyle().white_space == 0 || next.computedStyle().white_space == 1 || next.computedStyle().white_space == 4) &&
			    next.text.find_first_not_of(" \t\r\n\f") == std::string::npos) continue;
			const int edge = formattingEdgeNode(nodes, sibling, false);
			if (edge < 0) continue;
			return isLineBreak(nodes[edge]) || !isInlineLevelNode(nodes[edge]);
		}
		id = nodes[id].parent;
		if (id < 0) return true;
	}
	return true;
}

bool LayoutEngine::isCssInlineLevelBox(const Node &n, bool hypothetical)
{
	if (n.computedStyle().display == kDisplayNone || (n.computedStyle().display_explicit && !isInlineBoxDisplay(n.computedStyle()))) return false;
	if (!hypothetical && (n.computedStyle().float_side || isOutOfFlowPosition(n.computedStyle().position))) return false;
	if (!hypothetical && n.parent >= 0) {
		const Node &parent = Tree::instance().nodes()[n.parent];
		if (parent.computedStyle().display == kDisplayFlex || isDisplayGrid(parent.computedStyle())) return false;
	}
	if (n.type == NodeType::Text || n.type == NodeType::Image) return true;
	return inlineBoxView(n);
}

int LayoutEngine::clampSize(int size, int minSize, int maxSize) const
{
	if (minSize > 0 && size < minSize) size = minSize;
	if (maxSize != kUnset && size > maxSize) size = maxSize;
	return size;
}

int LayoutEngine::collectChildren(int parent, int *out, int max, bool skipAbs) const
{
	int n = 0;
	Node *nodes = Tree::instance().nodes();
	for (int child = nodes[parent].first_child; child >= 0; child = nodes[child].next_sibling) {
		if (isStructuralNodeType(nodes[child].type)) continue;
		if (isLayoutExcluded(nodes[child])) continue;
		if (suppressAnonymousWhitespace(nodes, parent, child)) continue;
		if (skipAbs && isOutOfFlowPosition(nodes[child].computedStyle().position)) continue;
		if (n < max) out[n++] = child;
	}
	// All consumers (layout, painting, and hit testing) start from this stable
	// order. Subsequent stable z-index/depth sorting preserves it for ties.
	// Absolutely positioned children have order 0 for painting and are excluded
	// by skipAbs when collecting actual flex/grid items for layout.
	if (nodes[parent].computedStyle().display == kDisplayFlex || isDisplayGrid(nodes[parent].computedStyle())) {
		auto order = [&](int child) { return isOutOfFlowPosition(nodes[child].computedStyle().position) ? 0 : nodes[child].computedStyle().order; };
		for (int i = 1; i < n; ++i) {
			const int child = out[i];
			int j = i;
			while (j > 0 && order(out[j - 1]) > order(child)) {
				out[j] = out[j - 1];
				--j;
			}
			out[j] = child;
		}
	}
	return n;
}

namespace {
// Neither result dimensions nor the second available box are used across
// passes. Keep this allocation alive through absolute-coordinate resolution,
// which can itself re-enter layoutNode(). Retained frames allocate nothing.
// One node's layouts in this pass: the size each available box it was laid
// out in produced. Ancestors measure their children at several boxes (a
// content probe, a flex basis, the final box), and every distinct box used to
// re-lay the child's whole subtree -- per nesting level, so a list of rows six
// flex boxes deep laid each label out ~170 times. A box seen before answers
// from here; the children are laid out only for the box the node ends up with
// (laid_*: repositionChildren and settleChildren below).
// Boxes remembered per node: package.json gea.build.ui.layoutCacheSlots
// (8 bytes each; embedded targets default to 1).
#ifndef GEA_LAYOUT_MEMO_SLOTS
#if defined(ESP_PLATFORM) || defined(PICO_BUILD)
#define GEA_LAYOUT_MEMO_SLOTS 1
#else
#define GEA_LAYOUT_MEMO_SLOTS 4
#endif
#endif
constexpr int kLayoutMemoSlots = GEA_LAYOUT_MEMO_SLOTS;
static_assert(kLayoutMemoSlots >= 1 && kLayoutMemoSlots <= 255, "GEA_LAYOUT_MEMO_SLOTS must be 1..255");
// Sizes are layout extents, as wide as the boxes they restore: a 16-bit
// memo truncated a 44000px box laid out with 32-bit extents.
struct LayoutPassMemo {
	layout_extent_t avail_w[kLayoutMemoSlots], avail_h[kLayoutMemoSlots];
	layout_extent_t result_w[kLayoutMemoSlots], result_h[kLayoutMemoSlots];
	// The box the node's children were last laid out for (laid_valid).
	layout_extent_t laid_w, laid_h;
	// The whole array is zeroed for each pass, so counts and validity bytes
	// replace generation tags without a global counter or invalidation scan.
	uint8_t slots, next, laid_valid;
};
static_assert(sizeof(LayoutPassMemo) <= sizeof(layout_extent_t) * (4 * kLayoutMemoSlots + 2) + 4);
LayoutPassMemo *gLayoutMemo = nullptr;
int gLayoutMemoCapacity = 0;
std::size_t gLayoutMemoPeakBytes = 0;

}  // namespace

void LayoutEngine::beginLayoutPass()
{
	endLayoutPass();
#if GEA_CSS_TABLES
	++gLayoutPassSerial;
	gLayoutPassOpen = true;
#endif
	gLayoutMemoCapacity = Tree::instance().nodeCount();
	const std::size_t bytes = sizeof(LayoutPassMemo) * gLayoutMemoCapacity;
	gLayoutMemo = bytes ? static_cast<LayoutPassMemo *>(gea::framework::memory::Allocator::allocatePreferSpiram(bytes)) : nullptr;
	if (gLayoutMemo) {
		std::memset(gLayoutMemo, 0, bytes);
#if defined(ESP_PLATFORM)
		const auto heapBytes = heap_caps_get_allocated_size(gLayoutMemo);
#else
		const auto heapBytes = bytes;
#endif
		gLayoutMemoPeakBytes = std::max(gLayoutMemoPeakBytes, heapBytes);
	}
	// Allocation failure disables memoization for this pass; layout remains
	// correct and its persistent available box still supports scoped relayout.
}

void LayoutEngine::endLayoutPass()
{
#if GEA_CSS_TABLES
	gLayoutPassOpen = false;
#endif
	gea::framework::memory::Allocator::free(gLayoutMemo);
	gLayoutMemo = nullptr;
	gLayoutMemoCapacity = 0;
}

void LayoutEngine::resetNodeLayoutState(int id)
{
	ensureLayoutState(id);
	auto &persistent = layoutState(id);
	persistent.memo_avail_w = persistent.memo_avail_h = 0;
	persistent.static_block_start = 0;
	persistent.static_block_axis = 0;
	invalidateMemo(id);
}

void LayoutEngine::releasePersistentLayoutStorage()
{
#if GEA_EMBEDDED_SHARED_STYLES
	std::vector<LayoutStatePageOwner>().swap(gLayoutStatePages);
	gLayoutStatePeakBytes = 0;
	gLayoutStatePeakAllocations = 0;
#endif
}

std::size_t LayoutEngine::persistentLayoutStorageBytes()
{
#if GEA_EMBEDDED_SHARED_STYLES
	return gLayoutStatePages.size() * sizeof(LayoutStatePage) + gLayoutStatePages.capacity() * sizeof(LayoutStatePageOwner);
#else
	return 0;
#endif
}

std::size_t LayoutEngine::persistentLayoutHeapBytes()
{
#if GEA_EMBEDDED_SHARED_STYLES && defined(ESP_PLATFORM)
	std::size_t bytes = gLayoutStatePages.capacity() ? heap_caps_get_allocated_size(gLayoutStatePages.data()) : 0;
	for (const auto &page : gLayoutStatePages) bytes += heap_caps_get_allocated_size(page.get());
	return bytes;
#else
	return persistentLayoutStorageBytes();
#endif
}

std::size_t LayoutEngine::persistentLayoutAllocationCount()
{
#if GEA_EMBEDDED_SHARED_STYLES
	return gLayoutStatePages.size() + (gLayoutStatePages.capacity() ? 1 : 0);
#else
	return 0;
#endif
}

std::size_t LayoutEngine::persistentLayoutPeakBytes()
{
#if GEA_EMBEDDED_SHARED_STYLES
	return gLayoutStatePeakBytes;
#else
	return 0;
#endif
}

std::size_t LayoutEngine::persistentLayoutPeakAllocations()
{
#if GEA_EMBEDDED_SHARED_STYLES
	return gLayoutStatePeakAllocations;
#else
	return 0;
#endif
}

std::size_t LayoutEngine::persistentLayoutStaticBytes()
{
#if GEA_EMBEDDED_SHARED_STYLES
	return sizeof(gLayoutStatePages) + sizeof(gLayoutStatePeakBytes) + sizeof(gLayoutStatePeakAllocations);
#else
	return 0;
#endif
}

void LayoutEngine::invalidateMemo(int id)
{
	layoutState(id).memo_pass = 0;
	if (gLayoutMemo && id < gLayoutMemoCapacity) gLayoutMemo[id] = {};
}

std::size_t LayoutEngine::memoEntryBytes()
{
	return sizeof(LayoutPassMemo);
}

std::size_t LayoutEngine::memoStorageBytes()
{
	return gLayoutMemo ? sizeof(LayoutPassMemo) * gLayoutMemoCapacity : 0;
}

std::size_t LayoutEngine::memoPeakHeapBytes()
{
	return gLayoutMemoPeakBytes;
}

void LayoutEngine::layoutNode(int id, int avail_w, int avail_h, bool intrinsicBoxEdges)
{
	const bool assignedWidth = std::exchange(gAssignedWidth, false);
	Node &node = Tree::instance().nodes()[id];
	if (isStructuralNodeType(node.type)) return;
	auto &persistent = layoutState(id);
	const Node *parent = node.parent >= 0 ? &Tree::instance().nodes()[node.parent] : nullptr;
	// Horizontal non-replaced floats and atomic inline boxes (inline-flex) use
	// the same min/max-content measurement and final used-width phase as
	// fit-content. Flex and grid items are blockified, so they are left alone;
	// orthogonal automatic inline sizing is handled separately.
	const bool shrinkFloat = node.type == NodeType::View && (node.computedStyle().float_side || isAtomicInline(node.computedStyle())) &&
	    !isOutOfFlowPosition(node.computedStyle().position) &&
	    (!parent || (parent->computedStyle().display != kDisplayFlex && !isDisplayGrid(parent->computedStyle()))) &&
	    node.computedStyle().width == kUnset && node.computedStyle().width_percent == kUnset && node.computedStyle().width_expression == -1 &&
	    writingMode(node) == 0;
	// CSS Writing Modes 7.3.2: an orthogonal flow root's automatic inline
	// size is fit-content. Measure before fixing the used size so cyclic
	// percentage gaps are zero in the probes but resolve in final layout.
	// Flex and grid items obtain their automatic sizes from those algorithms.
	const bool horizontalInline = writingMode(node) == 0;
	const bool orthogonalAuto = node.type == NodeType::View && parent &&
	    horizontalInline != (writingMode(*parent) == 0) &&
	    parent->computedStyle().display != kDisplayFlex && !isDisplayGrid(parent->computedStyle()) &&
	    !isOutOfFlowPosition(node.computedStyle().position) &&
	    (horizontalInline ? node.computedStyle().width : node.computedStyle().height) == kUnset &&
	    (horizontalInline ? node.computedStyle().width_percent : node.computedStyle().height_percent) == kUnset &&
	    (horizontalInline ? node.computedStyle().width_expression : node.computedStyle().height_expression) == -1;
	const bool intrinsicWidth = isIntrinsicSizeExpression(node.computedStyle().width_expression) && !intrinsicSizeScope(node, true);
	const bool horizontal = intrinsicWidth || !orthogonalAuto || horizontalInline;
	if ((intrinsicWidth || shrinkFloat || orthogonalAuto) &&
	    !intrinsicSizeScope(node, horizontal) && !flexBasisScope(node, horizontal)) {
		const int inherited = parent ? intrinsicSizeConstraint(*parent, horizontal) : 0;
		const int keyword = intrinsicWidth ? node.computedStyle().width_expression : kSizeFitContent;
		IntrinsicSizeScope scope(node, 1, horizontal);
		auto measure = [&](int mode) {
			scope.constraint = mode;
			const int available = mode == 1 ? 1 : 32767;
			layoutNode(id, horizontal ? available : avail_w, horizontal ? avail_h : available, true);
			return std::max(0, (horizontal ? node.layout.width : node.layout.height) - boxInsets(node.computedStyle(), horizontal));
		};
		if (inherited) {
			measure(keyword == kSizeMinContent ? 1 : keyword == kSizeMaxContent ? 2 : inherited);
			return;
		}
		const int minimum = keyword == kSizeMaxContent ? 0 : measure(1);
		const int maximum = keyword == kSizeMinContent ? minimum : std::max(minimum, measure(2));
#if GEA_CSS_BOX_EXPRESSIONS
		const int inlineBasis = node.parent >= 0 && writingMode(Tree::instance().nodes()[node.parent]) != 0 ? avail_h : avail_w;
		resolveLayoutBoxLengths(id, intrinsicBoxEdges ? 0 : inlineBasis);
#endif
		const int edges = boxInsets(node.computedStyle(), horizontal);
		const int stretch = std::max(0, (horizontal ? avail_w : avail_h) -
		    node.computedStyle().margin[horizontal ? 1 : 0] - node.computedStyle().margin[horizontal ? 3 : 2] - edges);
		scope.borderSize = edges + (keyword == kSizeMinContent ? minimum : keyword == kSizeMaxContent ? maximum : std::min(maximum, std::max(minimum, stretch)));
		scope.constraint = 0;
		layoutNode(id, avail_w, avail_h, intrinsicBoxEdges);
		return;
	}
	if (node.type == NodeType::Text && intrinsicWidthConstraint(node) == 1)
		avail_w = std::max(avail_w, TextRenderer::minContentWidth(node) + boxInsets(node.computedStyle(), true));
#if GEA_CSS_BOX_EXPRESSIONS
	const int inlineBasis = node.parent >= 0 && writingMode(Tree::instance().nodes()[node.parent]) != 0 ? avail_h : avail_w;
	if (resolveLayoutBoxLengths(id, intrinsicBoxEdges ? 0 : inlineBasis)) {
		invalidateMemo(id);
	}
#endif
	const bool memoizable = !gIntrinsicSizeScope && !gFlexBasisScope && avail_w >= INT16_MIN && avail_w <= INT16_MAX &&
	                        avail_h >= INT16_MIN && avail_h <= INT16_MAX;
	LayoutPassMemo uncached{};
	// New nodes created during this pass remain uncached until the next pass.
	// Never grow the array under recursive callers holding references into it.
	LayoutPassMemo *entry = gLayoutMemo && id < gLayoutMemoCapacity ? &gLayoutMemo[id] : nullptr;
	LayoutPassMemo &memo = entry ? *entry : uncached;
	if (memoizable && entry) {
		for (int k = 0; k < memo.slots; ++k) {
			if (memo.avail_w[k] != avail_w || memo.avail_h[k] != avail_h) continue;
			const bool sameBox = memo.result_w[k] == node.layout.width && memo.result_h[k] == node.layout.height;
			// A different box than it has now: the parent resized it since (a
			// stretch, a flex grow) and laid its children out for that one. Give
			// back the size this box produces and leave the children alone -- the
			// parent resizes it the same way again and repositionChildren() finds
			// them laid out for that box, or settleChildren() lays them out for
			// the box it keeps. A text, image or input lays out no children: its
			// own content follows the box, so it is laid out again.
			if (!sameBox && (!memo.laid_valid || node.type == NodeType::Text || node.type == NodeType::Image ||
			                 std::strcmp(tagFromId(node.tag_id), "input") == 0))
				break;
			node.layout.width = memo.result_w[k];
			node.layout.height = memo.result_h[k];
			persistent.memo_avail_w = static_cast<std::int16_t>(avail_w);
			persistent.memo_avail_h = static_cast<std::int16_t>(avail_h);
			persistent.memo_pass = 1;
			GEA_REFRESH_PERF(refreshPerfStatsMutable().treeLayoutMemoHits++);
			return;
		}
	}
	GEA_REFRESH_PERF(refreshPerfStatsMutable().treeLayoutNodeCalls++);
	LayoutNodePass pass(*this, id, avail_w, avail_h);
	if (assignedWidth) pass.markAssignedWidth();
	pass.run();
	const int beforeRatioWidth = node.layout.width, beforeRatioHeight = node.layout.height;
	applyPreferredRatio(node, avail_w, avail_h);
	if (node.first_child >= 0 && (node.layout.width != beforeRatioWidth || node.layout.height != beforeRatioHeight))
		LayoutNodePass(*this, id, node.layout.width, node.layout.height).repositionChildren();
	settleChildren(id);
#if GEA_CSS_CONTAINMENT
	// Size containment sizes the box as if it had no content (CSS Contain 3.2).
	// A node without contain pays the type check and one rare-style read.
	if (node.type == NodeType::View && (rstyle(node.computedStyle()).containment & 1) && writingMode(node) == 0 &&
	    !hasExplicitHeight(node) && !(scrollsOverflowY(node.computedStyle()) && node.layout.height > 0))
		node.layout.height = clampLayoutSize(node, boxInsets(node.computedStyle(), false), false);
#endif
#if GEA_CSS_LINE_CLAMP
	if (clampsLines(node)) {
		applyLineClamp(id);
		node.layout.line_clamp_owner = 1;
		// Balance the lines kept, then clamp again, until the clamp point stays.
		Node *nodes = Tree::instance().nodes();
		for (int round = 0; round < 4 && recordClampBalance(nodes, id, id, *this); ++round) {
			LayoutNodePass again(*this, id, avail_w, avail_h);
			if (assignedWidth) again.markAssignedWidth();
			again.run();
			applyLineClamp(id);
		}
		forgetClampBalance(nodes, id);
	} else if (node.layout.line_clamp_owner) {
		// The container stopped clamping: lift the state its last clamp left.
		clearLineClamp(Tree::instance().nodes(), id);
		node.layout.line_clamp_owner = 0;
	}
#endif
	noteChildrenLaid(id);
	if (node.parent < 0) {
		// The initial containing block places the root; there is no parent
		// layout pass to position its margin box or apply float alignment.
		node.layout.x = node.computedStyle().float_side == 2
		    ? avail_w - node.layout.width - node.computedStyle().margin[1]
		    : node.computedStyle().margin[3];
		node.layout.y = node.computedStyle().margin[0];
	}
	if (memoizable) {
		persistent.memo_avail_w = static_cast<std::int16_t>(avail_w);
		persistent.memo_avail_h = static_cast<std::int16_t>(avail_h);
		persistent.memo_pass = 1;
		int slot = 0;
		while (slot < memo.slots && (memo.avail_w[slot] != avail_w || memo.avail_h[slot] != avail_h)) ++slot;
		if (slot == memo.slots) {
			if (memo.slots < kLayoutMemoSlots) {
				slot = memo.slots++;
			} else {
				slot = memo.next;
				memo.next = static_cast<uint8_t>((memo.next + 1) % kLayoutMemoSlots);
			}
		}
		memo.avail_w[slot] = static_cast<layout_extent_t>(avail_w);
		memo.avail_h[slot] = static_cast<layout_extent_t>(avail_h);
		memo.result_w[slot] = node.layout.width;
		memo.result_h[slot] = node.layout.height;
	} else {
		// An out-of-range or scoped measurement is not recorded. The sizes the
		// node's other boxes produced still stand: they never depend on its
		// current box (a hit hands back its own size, and the children follow
		// via repositionChildren/settleChildren).
		persistent.memo_pass = 0;
	}
}

void LayoutEngine::repositionChildren(int id)
{
	Node *node = &Tree::instance().nodes()[id];
	// Its children are already laid out for the box it has: nothing in the
	// tree changes within a pass, so laying them out again changes nothing.
	if (childrenLaidFor(id)) return;
	GEA_REFRESH_PERF(refreshPerfStatsMutable().treeLayoutRepositionCalls++);
	LayoutNodePass(*this, id, node->layout.width, node->layout.height).repositionChildren();
	settleChildren(id);
#if GEA_CSS_LINE_CLAMP
	if (clampsLines(*node)) {
		applyLineClamp(id);
		node->layout.line_clamp_owner = 1;
	} else if (node->layout.line_clamp_owner) {
		clearLineClamp(Tree::instance().nodes(), id);
		node->layout.line_clamp_owner = 0;
	}
#endif
	noteChildrenLaid(id);
}

bool LayoutEngine::childrenLaidFor(int id) const
{
	if (!gLayoutMemo || id < 0 || id >= gLayoutMemoCapacity) return false;
	const LayoutPassMemo &memo = gLayoutMemo[id];
	const Node &node = Tree::instance().nodes()[id];
	return memo.laid_valid && memo.laid_w == node.layout.width && memo.laid_h == node.layout.height;
}

void LayoutEngine::noteChildrenLaid(int id)
{
	if (!gLayoutMemo || id < 0 || id >= gLayoutMemoCapacity) return;
	LayoutPassMemo &memo = gLayoutMemo[id];
	const Node &node = Tree::instance().nodes()[id];
	memo.laid_w = node.layout.width;
	memo.laid_h = node.layout.height;
	memo.laid_valid = 1;
}

// A child measured again kept the children it had laid out for a larger box
// the parent gave it before (layoutNode's resized-memo path). When the parent
// did not give it that box again this time, lay them out for the box it has.
void LayoutEngine::settleChildren(int id)
{
	if (!gLayoutMemo) return;
	Node *nodes = Tree::instance().nodes();
	for (int child = nodes[id].first_child; child >= 0; child = nodes[child].next_sibling) {
		if (child >= gLayoutMemoCapacity || !gLayoutMemo[child].laid_valid) continue;
		if (nodes[child].type == NodeType::Text || nodes[child].type == NodeType::Image) continue;
		if (!childrenLaidFor(child)) repositionChildren(child);
	}
}

bool LayoutEngine::layoutNodeScoped(int scope, int treeRoot)
{
	Tree &tree = Tree::instance();
	Node *nodes = tree.nodes();
	const int nodeCount = tree.nodeCount();
	if (scope < 0 || scope >= nodeCount) return false;
#if GEA_CSS_WRITING_MODE
	// A vertical flow lays out whole, from its root (VerticalFlow): a scope
	// inside one moves up to that root.
	while (nodes[scope].render.vertical_flow && nodes[scope].parent >= 0 && nodes[nodes[scope].parent].render.vertical_flow)
		scope = nodes[scope].parent;
#endif
#if GEA_CSS_TABLES
	// A table places its parts (layoutTable): a scope on one moves up to it.
	while (tableRole(nodes[scope].computedStyle()) > kTableRoleTable && nodes[scope].parent >= 0) scope = nodes[scope].parent;
#endif
	Node &a = nodes[scope];
	auto &persistent = layoutState(scope);
	if (persistent.memo_pass == 0) {
		GEA_REFRESH_PERF(refreshPerfStatsMutable().treeScopedRejectReason = 2);
		GEA_REFRESH_PERF(refreshPerfStatsMutable().treeScopedRejectNode = scope);
		return false;
	}
	if (!LayoutNodePass(*this, scope, persistent.memo_avail_w, persistent.memo_avail_h).containsChildMargins()) {
		GEA_REFRESH_PERF(refreshPerfStatsMutable().treeScopedRejectReason = 5);
		GEA_REFRESH_PERF(refreshPerfStatsMutable().treeScopedRejectNode = scope);
		return false;
	}

	auto inScope = [&](int node) {
		for (int c = node; c >= 0 && c < nodeCount; c = nodes[c].parent) {
			if (c == scope) return true;
		}
		return false;
	};
	// A display:none subtree in the scope (a `<window>`, laid out as its own
	// root) is not laid out by this pass, and its absolute coordinates are not
	// resolved by it either -- resolveAbsoluteCoords stops at the excluded box.
	// Re-placing its positioned nodes here left them in parent-relative space:
	// a window's face dots and rule were drawn from the window's corner after
	// every refresh of the tree around it.
	auto laidOutInScope = [&](int node) {
		for (int c = node; c >= 0 && c < nodeCount; c = nodes[c].parent) {
			if (c == scope) return true;
			if (isLayoutExcluded(nodes[c])) return false;
		}
		return false;
	};
	// The scope's proper descendants in node-index order -- the order the
	// whole-tree scans below used to visit them in, at the cost of the subtree
	// rather than of every node in the tree (a ticking legend row re-lays
	// three nodes; scanning all of them, twice, cost more than its layout).
	constexpr int kMaxScopeDescendants = 64;
	int descendants[kMaxScopeDescendants];
	int descendantCount = 0;
	bool descendantsOverflow = false;
	{
		int stack[kMaxScopeDescendants];
		int depth = 0;
		for (int child = a.first_child; child >= 0 && child < nodeCount; child = nodes[child].next_sibling) {
			if (isLayoutExcluded(nodes[child])) continue;
			if (depth == kMaxScopeDescendants) { descendantsOverflow = true; break; }
			stack[depth++] = child;
		}
		while (depth > 0 && !descendantsOverflow) {
			const int id = stack[--depth];
			if (descendantCount == kMaxScopeDescendants) { descendantsOverflow = true; break; }
			descendants[descendantCount++] = id;
			for (int child = nodes[id].first_child; child >= 0 && child < nodeCount; child = nodes[child].next_sibling) {
				if (isLayoutExcluded(nodes[child])) continue;
				if (depth == kMaxScopeDescendants) { descendantsOverflow = true; break; }
				stack[depth++] = child;
			}
		}
		if (!descendantsOverflow) std::sort(descendants, descendants + descendantCount);
	}
	// Visits every proper descendant of the scope, in index order.
	auto forEachDescendant = [&](auto &&visit) {
		if (!descendantsOverflow) {
			for (int k = 0; k < descendantCount; ++k)
				if (!visit(descendants[k])) return;
			return;
		}
		for (int i = 0; i < nodeCount; ++i) {
			if (i == scope || !laidOutInScope(i)) continue;
			if (!visit(i)) return;
		}
	};

	// Absolute descendants positioned against a containing block OUTSIDE the
	// scope mix coordinate spaces (the global containing-block pass runs in
	// pre-resolve relative space) — those trees must take the full path. The
	// scope itself is exempt: its own position is restored below, never
	// recomputed, and a size change is rejected by the dims check. Testing it
	// here refused every absolutely placed scope (Ember's temperature readout,
	// then its screen), so each tick of a number fell back to a full relayout.
	bool escapes = false;
	forEachDescendant([&](int i) {
		const Node &n = nodes[i];
		if (n.parent < 0 || !isOutOfFlowPosition(n.computedStyle().position) || isLayoutExcluded(n)) return true;
		const int containing = containingBlockForAbsoluteNode(i, treeRoot, nodes);
		if (containing >= 0 && !inScope(containing)) {
			GEA_REFRESH_PERF(refreshPerfStatsMutable().treeScopedRejectNode = i);
			escapes = true;
			return false;
		}
		return true;
	});
	if (escapes) return false;

	const int prevX = a.layout.x;
	const int prevY = a.layout.y;
	const int prevW = a.layout.width;
	const int prevH = a.layout.height;
	Pass layoutPass;
	layoutNode(scope, persistent.memo_avail_w, persistent.memo_avail_h);
	const bool widthChanged = a.layout.width != prevW;
	const bool heightChanged = a.layout.height != prevH;
	if (widthChanged || heightChanged) {
		// layoutNode() derives an auto-sized scope from its content. Restore an
		// axis only when the parent genuinely owns that axis (stretch, grid,
		// flex-grow/basis) or the scope has an explicit size. Otherwise the new
		// intrinsic size must propagate through the parent: reject this scope so
		// refresh() retries at a stable ancestor. Treating every changed axis as
		// parent-owned kept a city chip at its placeholder width when "--" became
		// "13°", forcing flex-shrink to turn the shorter "Berlin" into "Ber…".
		bool parentOwnsWidth = hasExplicitWidth(a);
		bool parentOwnsHeight = hasExplicitHeight(a);
		if (a.parent >= 0 && a.parent < nodeCount) {
			const Node &parent = nodes[a.parent];
			if (isDisplayGrid(parent.computedStyle())) {
				const int inlineAlign = (GEA_CSS_JUSTIFY_SELF ? rstyle(a.computedStyle()).justify_self : -1) >= 0 ? (GEA_CSS_JUSTIFY_SELF ? rstyle(a.computedStyle()).justify_self : -1) : parent.computedStyle().justify_items;
				const int blockAlign = a.computedStyle().align_self >= 0 ? a.computedStyle().align_self : parent.computedStyle().align_items;
				const int alignX = writingMode(parent) == 0 ? inlineAlign : blockAlign;
				const int alignY = writingMode(parent) == 0 ? blockAlign : inlineAlign;
				parentOwnsWidth = parentOwnsWidth || (alignX == 0 && !(a.computedStyle().margin_auto & 10));
				parentOwnsHeight = parentOwnsHeight || (alignY == 0 && !(a.computedStyle().margin_auto & 5));
			} else {
				const bool row = usesRowLayout(parent.computedStyle());
				const bool parentOwnsMain = a.computedStyle().flex > 0 || hasFlexBasis(a);
				const int crossAlign = a.computedStyle().align_self >= 0 ? a.computedStyle().align_self : parent.computedStyle().align_items;
				const bool parentOwnsCross = crossAlign == 0;
				parentOwnsWidth = parentOwnsWidth || (row ? parentOwnsMain : parentOwnsCross);
				parentOwnsHeight = parentOwnsHeight || (row ? parentOwnsCross : parentOwnsMain);
			}
		}
		if ((widthChanged && !parentOwnsWidth) || (heightChanged && !parentOwnsHeight)) {
			// Undo the attempt: a scope laid as its own root has no parent pass to
			// stretch or place it, so the size it produced is not the one an
			// in-flow pass gives it. Left in place (and memoized under the same
			// available box), the retry at an ancestor or the caller's full pass
			// takes it as already laid and keeps it: a stretched block shrank to
			// its content and stayed that way. Its descendants were laid for that
			// box too (a centered card placed in the shrunk block), so their
			// results go as well.
			a.layout.width = static_cast<std::int16_t>(prevW);
			a.layout.height = static_cast<std::int16_t>(prevH);
			invalidateMemo(scope);
			forEachDescendant([&](int i) {
				invalidateMemo(i);
				return true;
			});
			GEA_REFRESH_PERF(refreshPerfStatsMutable().treeScopedRejectReason = 4);
			GEA_REFRESH_PERF(refreshPerfStatsMutable().treeScopedRejectNode = scope);
			return false;
		}

		// A parent-owned box cannot be reproduced by laying only the child's
		// subtree. Put those dimensions back and position its descendants inside
		// the same box exactly as the omitted parent pass would.
		a.layout.width = prevW;
		a.layout.height = prevH;
		repositionChildren(scope);
	}
	a.layout.x = prevX;
	a.layout.y = prevY;

	// Scoped equivalent of the root containing-block pass (both the node and
	// its containing block are inside the scope, in the same relative space).
	forEachDescendant([&](int i) {
		if (isLayoutExcluded(nodes[i]) || !isOutOfFlowPosition(nodes[i].computedStyle().position) || nodes[i].parent < 0) return true;
		if (layoutState(i).static_block_axis == kVerticalFlowPlaced) return true;
		const int containing = containingBlockForAbsoluteNode(i, scope, nodes);
		if (containing >= 0) positionAbsoluteNodeInContainingBlock(i, containing, nodes);
		return true;
	});

	int childParentX = a.layout.x;
	int childParentY = a.layout.y;
	if (a.computedStyle().overflow == 2) {
		if (scrollsOverflowX(a.computedStyle())) childParentX -= a.layout.scroll_x;
		if (scrollsOverflowY(a.computedStyle())) childParentY -= a.layout.scroll_y;
	}
	for (int child = a.first_child; child >= 0; child = nodes[child].next_sibling) {
		resolveAbsoluteCoords(child, childParentX, childParentY);
	}
	return true;
}

#if GEA_CSS_STICKY
namespace {

// The position offset macros select a side at compile time.
template <int side>
int stickyInsetFor(const Node &node, int basis)
{
	int inset = GEA_CSS_POSITION_PX(node.computedStyle(), side) != kUnset ? GEA_CSS_POSITION_PX(node.computedStyle(), side) : 0;
	if (GEA_CSS_POSITION_PERCENT(node.computedStyle(), side) != kUnset) inset += basis * GEA_CSS_POSITION_PERCENT(node.computedStyle(), side) / 1000;
	return inset;
}

int stickyInset(const Node &node, int side, int basis)
{
	switch (side) {
	case 0: return stickyInsetFor<0>(node, basis);
	case 1: return stickyInsetFor<1>(node, basis);
	case 2: return stickyInsetFor<2>(node, basis);
	default: return stickyInsetFor<3>(node, basis);
	}
}

bool hasStickyInset(const Node &node, int side)
{
	switch (side) {
	case 0: return hasPositionOffsetValue<0>(node);
	case 1: return hasPositionOffsetValue<1>(node);
	case 2: return hasPositionOffsetValue<2>(node);
	default: return hasPositionOffsetValue<3>(node);
	}
}

// position: sticky (CSS Position 3): shift the box, never out of its
// containing block, just enough to keep it inset from its scrollport edges.
// `port` is that scrollport, x0 y0 x1 y1 exclusive, in resolved coordinates.
void applyStickyOffset(Node &node, const Node &block, const int port[4])
{
	const int portW = port[2] - port[0], portH = port[3] - port[1];
	auto axis = [&](int start, int size, int marginStart, int marginEnd, int portStart, int portEnd,
	                int blockStart, int blockEnd, int startSide, int endSide, int basis) {
		int shift = 0;
		if (hasStickyInset(node, startSide)) {
			const int limit = portStart + stickyInset(node, startSide, basis);
			if (start < limit) shift = std::min(limit - start, std::max(0, blockEnd - marginEnd - (start + size)));
		}
		if (hasStickyInset(node, endSide)) {
			const int limit = portEnd - stickyInset(node, endSide, basis);
			if (start + size + shift > limit)
				shift = std::max(limit - (start + size), std::min(0, blockStart + marginStart - start));
		}
		return shift;
	};
	const int blockX0 = block.layout.x + boxInset(block.computedStyle(), 3), blockX1 = block.layout.x + block.layout.width - boxInset(block.computedStyle(), 1);
	const int blockY0 = block.layout.y + boxInset(block.computedStyle(), 0), blockY1 = block.layout.y + block.layout.height - boxInset(block.computedStyle(), 2);
	node.layout.y += axis(node.layout.y, node.layout.height, node.computedStyle().margin[0], node.computedStyle().margin[2], port[1], port[3],
	                      blockY0, blockY1, 0, 2, portH);
	node.layout.x += axis(node.layout.x, node.layout.width, node.computedStyle().margin[3], node.computedStyle().margin[1], port[0], port[2],
	                      blockX0, blockX1, 3, 1, portW);
}

// A scroll container's padding box, in resolved coordinates.
void scrollportOf(const Node &node, int port[4])
{
	port[0] = node.layout.x + computedBorderWidth(node.computedStyle(), 3);
	port[1] = node.layout.y + computedBorderWidth(node.computedStyle(), 0);
	port[2] = node.layout.x + node.layout.width - computedBorderWidth(node.computedStyle(), 1);
	port[3] = node.layout.y + node.layout.height - computedBorderWidth(node.computedStyle(), 2);
}

// The scrollport resolveAbsoluteCoords hands `id`: its nearest ancestor that
// establishes one, or the viewport (-1).
int scrollportOwner(int id, const Node *nodes)
{
	for (int ancestor = nodes[id].parent; ancestor >= 0; ancestor = nodes[ancestor].parent)
		if (overflowEstablishesContext(nodes[ancestor].computedStyle())) return ancestor;
	return -1;
}

void noteStickyBox(int id, const Node &node, int dx, int dy)
{
	TreeState &state = treeState();
	const TreeState::StickyBox box{static_cast<std::int16_t>(id), static_cast<std::int16_t>(dx), static_cast<std::int16_t>(dy),
	                               static_cast<std::int16_t>(node.layout.x), static_cast<std::int16_t>(node.layout.y)};
	for (int i = 0; i < state.stickyCount; ++i) {
		if (state.stickyBoxes[i].node != id) continue;
		state.stickyBoxes[i] = box;
		return;
	}
	if (state.stickyCount == TreeState::kMaxStickyBoxes) state.stickyOverflow = true;
	else state.stickyBoxes[state.stickyCount++] = box;
}

// A subtree pass places the sticky boxes inside `id` again.
void forgetStickyBoxesIn(int id, const Node *nodes, int nodeCount)
{
	TreeState &state = treeState();
	for (int i = 0; i < state.stickyCount;) {
		int cursor = state.stickyBoxes[i].node;
		while (cursor >= 0 && cursor < nodeCount && cursor != id) cursor = nodes[cursor].parent;
		if (cursor == id) state.stickyBoxes[i] = state.stickyBoxes[--state.stickyCount];
		else ++i;
	}
}

void translateDescendants(Node *nodes, int id, int dx, int dy)
{
	for (int child = nodes[id].first_child; child >= 0; child = nodes[child].next_sibling) {
		nodes[child].layout.x += dx;
		nodes[child].layout.y += dy;
		translateDescendants(nodes, child, dx, dy);
	}
}

}  // namespace

int LayoutEngine::stickyBoxesScrolledBy(int scrollNode, int *slots)
{
	const TreeState &state = treeState();
	if (state.stickyOverflow) return -1;
	const Node *nodes = Tree::instance().nodes();
	const int nodeCount = Tree::instance().nodeCount();
	int count = 0;
	for (int i = 0; i < state.stickyCount; ++i) {
		const TreeState::StickyBox &box = state.stickyBoxes[i];
		if (box.node >= nodeCount) continue;
		// Only a box under the scroll node moves with it, and its offset holds
		// when a scrollport below the scroll node moves along with it.
		bool under = false, nested = false;
		for (int ancestor = nodes[box.node].parent; ancestor >= 0; ancestor = nodes[ancestor].parent) {
			if (ancestor == scrollNode) {
				under = true;
				break;
			}
			if (overflowEstablishesContext(nodes[ancestor].computedStyle())) break;
			if (nodes[ancestor].computedStyle().position == kPositionSticky) nested = true;
		}
		if (!under) continue;
		const Node &node = nodes[box.node];
		if (nested || node.computedStyle().position != kPositionSticky || isDisplayNone(node.computedStyle()) ||
		    node.layout.x != box.x || node.layout.y != box.y)
			return -1;
		slots[count++] = i;
	}
	return count;
}

void LayoutEngine::restickScrolledBox(int slot, int *dx, int *dy)
{
	Node *nodes = Tree::instance().nodes();
	TreeState::StickyBox &box = treeState().stickyBoxes[slot];
	Node &node = nodes[box.node];
	int port[4] = {0, 0, Tree::instance().mountedWidth(), Tree::instance().mountedHeight()};
	const int owner = scrollportOwner(box.node, nodes);
	if (owner >= 0) scrollportOf(nodes[owner], port);
	// The shift carried the box with the content: take its offset out, then
	// stick it again as resolveAbsoluteCoordsIn would.
	node.layout.x -= box.dx;
	node.layout.y -= box.dy;
	const int flowX = node.layout.x, flowY = node.layout.y;
	applyStickyOffset(node, nodes[node.parent], port);
	*dx = node.layout.x - flowX - box.dx;
	*dy = node.layout.y - flowY - box.dy;
	box.dx = static_cast<std::int16_t>(node.layout.x - flowX);
	box.dy = static_cast<std::int16_t>(node.layout.y - flowY);
	box.x = node.layout.x;
	box.y = node.layout.y;
	if (*dx || *dy) translateDescendants(nodes, box.node, *dx, *dy);
}
#endif

void LayoutEngine::resolveAbsoluteCoords(int id, int parent_x, int parent_y)
{
#if GEA_CSS_STICKY
	Node *nodes = Tree::instance().nodes();
	TreeState &state = treeState();
	if (nodes[id].parent < 0) {
		state.stickyPresent = false;
		state.stickyCount = 0;
		state.stickyOverflow = false;
	} else if (state.stickyCount) {
		forgetStickyBoxesIn(id, nodes, Tree::instance().nodeCount());
	}
	// A subtree pass (scoped relayout) inherits its nearest scroll container's
	// scrollport; its ancestors are already resolved.
	int port[4] = {0, 0, Tree::instance().mountedWidth(), Tree::instance().mountedHeight()};
	for (int ancestor = nodes[id].parent; ancestor >= 0; ancestor = nodes[ancestor].parent) {
		if (!overflowEstablishesContext(nodes[ancestor].computedStyle())) continue;
		scrollportOf(nodes[ancestor], port);
		break;
	}
	resolveAbsoluteCoordsIn(id, parent_x, parent_y, port);
#else
	resolveAbsoluteCoordsIn(id, parent_x, parent_y, nullptr);
#endif
}

void LayoutEngine::resolveAbsoluteCoordsIn(int id, int parent_x, int parent_y, const int *scrollport)
{
	Node *nodes = Tree::instance().nodes();
	Node *node = &nodes[id];
	if (isLayoutExcluded(*node)) return;
	if (node->parent < 0) resolveAbsoluteContainingBlocks(id);
	if (!isViewportFixed(*node)) {
		node->layout.x += parent_x;
		node->layout.y += parent_y;
	}
#if GEA_CSS_STICKY
	if (node->computedStyle().position == kPositionSticky && node->parent >= 0 && !isDisplayNone(node->computedStyle())) {
		const int flowX = node->layout.x, flowY = node->layout.y;
		applyStickyOffset(*node, nodes[node->parent], scrollport);
		noteStickyBox(id, *node, node->layout.x - flowX, node->layout.y - flowY);
		treeState().stickyPresent = true;
	}
#endif

	int childParentX = node->layout.x;
	int childParentY = node->layout.y;
	if (node->computedStyle().overflow == 2) {
		if (scrollsOverflowX(node->computedStyle())) childParentX -= node->layout.scroll_x;
		if (scrollsOverflowY(node->computedStyle())) childParentY -= node->layout.scroll_y;
	}
#if GEA_CSS_STICKY
	// A scroll container's padding box is the scrollport of sticky descendants.
	int port[4];
	if (overflowEstablishesContext(node->computedStyle())) {
		scrollportOf(*node, port);
		scrollport = port;
	}
#endif

	for (int child = node->first_child; child >= 0; child = nodes[child].next_sibling) {
		resolveAbsoluteCoordsIn(child, childParentX, childParentY, scrollport);
	}
}

}  // namespace gea::embedded::ui
