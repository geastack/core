// SPDX-License-Identifier: Apache-2.0
#include "internal.h"
#include "display.h"
#include "memory.h"
#include "graphics/font.h"
#include "refresh_perf.h"
#include "tree_state.h"
#include "css_atom.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

// ESP-IDF system headers may define quad as a compatibility type macro.
#ifdef quad
#undef quad
#endif

#ifndef GEA_EMBEDDED_RENDER_HOT_SRAM
#define GEA_EMBEDDED_RENDER_HOT_SRAM 0
#endif

#if GEA_EMBEDDED_RENDER_HOT_SRAM
#define GEA_TEXT_HOT_SRAM __attribute__((noinline, noclone, section(".time_critical.gea_text.record")))
#else
#define GEA_TEXT_HOT_SRAM
#endif

#if GEA_CSS_WRITING_MODE
// render.cpp: the replaying core (0 or 1), for per-core scratch.
extern "C" int gea_current_render_core();
#endif

namespace gea::embedded::ui {

namespace {

struct ScopedRefreshStat
{
	std::int64_t start;
	std::int64_t &slot;

	explicit ScopedRefreshStat(std::int64_t &slot)
		: start(refreshPerfNowUs()), slot(slot)
	{
	}

	~ScopedRefreshStat()
	{
		slot += refreshPerfNowUs() - start;
	}
};

bool hasTransformState(const Node &node)
{
	return hasIndividualLinearTransform(rstyle(node.computedStyle())) || hadIndividualLinearTransform(node.render) ||
	       rstyle(node.computedStyle()).transform_rotate != 0 ||
	       node.render.previous_transform_rotate != 0 ||
	       rstyle(node.computedStyle()).transform_rotate_x != 0 ||
	       node.render.previous_transform_rotate_x != 0 ||
	       rstyle(node.computedStyle()).transform_rotate_y != 0 ||
	       node.render.previous_transform_rotate_y != 0 ||
	       composedTranslateX(rstyle(node.computedStyle())) != 0 ||
	       node.render.previous_transform_translate_x != 0 ||
	       composedTranslateY(rstyle(node.computedStyle())) != 0 ||
	       node.render.previous_transform_translate_y != 0 ||
	       composedTranslateZ(rstyle(node.computedStyle())) != 0 ||
	       node.render.previous_transform_translate_z != 0 ||
	       composedTranslateXPercent(rstyle(node.computedStyle())) != 0 ||
	       node.render.previous_transform_translate_x_percent != 0 ||
	       composedTranslateYPercent(rstyle(node.computedStyle())) != 0 ||
	       node.render.previous_transform_translate_y_percent != 0 ||
	       rstyle(node.computedStyle()).transform_scale_x != 1000 ||
	       node.render.previous_transform_scale_x != 1000 ||
	       rstyle(node.computedStyle()).transform_scale_y != 1000 ||
	       rstyle(node.computedStyle()).transform_scale_z != 1000 ||
	       node.render.previous_transform_scale_y != 1000 ||
	       node.render.previous_transform_scale_z != 1000 ||
	       rstyle(node.computedStyle()).perspective > 0 ||
	       node.render.previous_perspective > 0;
}

constexpr int kBitmapFontWidth = gea::framework::graphics::BitmapFont8x16::kWidth;
constexpr int kBitmapFontHeight = gea::framework::graphics::BitmapFont8x16::kHeight;
constexpr int kWrappedLineBufferBytes = 512;

// Line-break cache for TextDrawer. drawRasterizedWrapped / drawBitmapWrapped
// previously iterated every line of a text command in their inner per-char
// glyph-advance loop just to find where each line ends — even for lines that
// would be skipped by the Y-clip check. With many text commands re-rendered
// each scroll frame (typography uses ~40 paragraphs of varied font specimens)
// and per-chunk streaming replaying the same command across multiple chunks,
// this per-line layout work piles up.
//
// The cache stores chars-per-line + lineWidth-per-line for the most recently
// laid-out text commands, keyed by (text_ptr, content fingerprint, maxWidth,
// fontId, fontSize, lineHeight, scale_times_256). On hit, the inner glyph-
// advance loop is skipped entirely — the renderer iterates the cached chars[]
// array and only emits draw calls for in-clip lines.
//
// Direct-mapped by a hash of text_ptr; collisions overwrite. Capped at 64
// lines per entry — text commands with more lines fall back to the original
// uncached path (a paragraph that long would already be unusual for a
// 502-px-tall display).
#ifndef GEA_EMBEDDED_LINE_BREAK_CACHE_SLOTS
#define GEA_EMBEDDED_LINE_BREAK_CACHE_SLOTS 16
#endif
#ifndef GEA_EMBEDDED_LINE_BREAK_CACHE_LINES
#define GEA_EMBEDDED_LINE_BREAK_CACHE_LINES 64
#endif

constexpr int kLineBreakCacheSlots = GEA_EMBEDDED_LINE_BREAK_CACHE_SLOTS;  // must be power of two
constexpr int kMaxCachedLines = GEA_EMBEDDED_LINE_BREAK_CACHE_LINES;
static_assert(kLineBreakCacheSlots > 0);
static_assert((kLineBreakCacheSlots & (kLineBreakCacheSlots - 1)) == 0);
static_assert(kMaxCachedLines > 0);

struct LineBreakCacheEntry {
	const char *textPtr = nullptr;
	std::uint32_t textHash = 0;
	int maxWidth = -1;
	// The first line of an inline continuation gets a different budget and origin
	// than the rest, so two runs of the same string at the same maxWidth can break
	// differently — the indent is part of the key.
	int firstLineIndent = 0;
	int fontId = -2;
	int fontSize = -1;
	#if GEA_CSS_FONT_STRETCH
	int fontWeight = 400;
	int fontStretch = 1000;
#endif
	int lineHeight = 0;
	int lineCount = 0;
	std::uint16_t renderBytes[kMaxCachedLines];
	std::uint16_t consumedBytes[kMaxCachedLines];
	std::uint16_t lineWidths[kMaxCachedLines];
};

GEA_EXT_BSS LineBreakCacheEntry gLineBreakCache[kLineBreakCacheSlots];

inline std::uint32_t hashTextEnds(const char *text, int bytes)
{
	// 32-bit FNV-1a over the byte count and the first and last 16 bytes (the
	// whole text up to 32). A hash of the first 16 bytes alone took a text
	// that reused another's buffer and shared its prefix for that text, and
	// painted its line breaks, cutting the last line.
	std::uint32_t h = 2166136261u;
	h = (h ^ static_cast<std::uint32_t>(bytes & 0xff)) * 16777619u;
	h = (h ^ static_cast<std::uint32_t>((bytes >> 8) & 0xff)) * 16777619u;
	const int head = bytes < 16 ? bytes : 16;
	for (int i = 0; i < head; i++) h = (h ^ static_cast<unsigned char>(text[i])) * 16777619u;
	for (int i = bytes > 32 ? bytes - 16 : head; i < bytes; i++) h = (h ^ static_cast<unsigned char>(text[i])) * 16777619u;
	return h;
}

inline int lineBreakCacheSlot(const char *text, int maxWidth)
{
	auto ptr = reinterpret_cast<std::uintptr_t>(text);
	std::uint32_t mix = static_cast<std::uint32_t>(ptr) ^ static_cast<std::uint32_t>(ptr >> 16);
	mix ^= static_cast<std::uint32_t>(maxWidth);
	mix *= 0x9e3779b1u;
	return static_cast<int>(mix & (kLineBreakCacheSlots - 1));
}

inline int textDecorationThickness(int fontSize)
{
	if (fontSize <= 0) fontSize = kBitmapFontHeight;
	int thickness = (fontSize + 11) / 12;
	return thickness < 1 ? 1 : thickness;
}

inline int textDecorationY(int textTop, int fontSize, int thickness, int decoration)
{
	if (fontSize <= 0) fontSize = kBitmapFontHeight;
	int center = textTop;
	if (decoration == 2)
		center = textTop + (fontSize * 62 + 50) / 100;
	else if (decoration == 1)
		center = textTop + (fontSize * 88 + 50) / 100;

	int y = center - thickness / 2;
	if (y < textTop) y = textTop;
	const int maxY = textTop + fontSize - thickness;
	if (y > maxY) y = maxY;
	return y;
}

inline int minInt(int a, int b)
{
	return a < b ? a : b;
}

inline int maxInt(int a, int b)
{
	return a > b ? a : b;
}

inline int roundedHalf(int value)
{
	return value >= 0 ? (value + 1) / 2 : (value - 1) / 2;
}

inline float clampFloat(float value, float minValue, float maxValue)
{
	if (value < minValue) return minValue;
	if (value > maxValue) return maxValue;
	return value;
}

bool currentTransformChainIsPureTranslate(const Node &node, float *outX, float *outY)
{
	const Tree &tree = Tree::instance();
	const Node *nodes = tree.nodes();
	const int count = tree.nodeCount();
	int id = -1;
	if (nodes && &node >= nodes && &node < nodes + count)
		id = static_cast<int>(&node - nodes);

	float dx = 0.0f;
	float dy = 0.0f;
	bool anyTranslate = false;
	for (;;) {
		const Node &n = id >= 0 ? tree.node(id) : node;
		if (hasIndividualLinearTransform(rstyle(n.computedStyle())) || (rstyle(n.computedStyle()).transform_rotate % 3600) != 0 ||
		    (rstyle(n.computedStyle()).transform_rotate_x % 3600) != 0 ||
		    (rstyle(n.computedStyle()).transform_rotate_y % 3600) != 0 ||
		    composedTranslateZ(rstyle(n.computedStyle())) != 0 ||
		    rstyle(n.computedStyle()).transform_scale_x != 1000 ||
		    rstyle(n.computedStyle()).transform_scale_y != 1000 ||
		    rstyle(n.computedStyle()).transform_scale_z != 1000 ||
		    rstyle(n.computedStyle()).perspective > 0)
			return false;

		const float localDx = static_cast<float>(composedTranslateX(rstyle(n.computedStyle()))) +
		                      static_cast<float>(n.layout.width) * static_cast<float>(composedTranslateXPercent(rstyle(n.computedStyle()))) * 0.001f;
		const float localDy = static_cast<float>(composedTranslateY(rstyle(n.computedStyle()))) +
		                      static_cast<float>(n.layout.height) * static_cast<float>(composedTranslateYPercent(rstyle(n.computedStyle()))) * 0.001f;
		if (localDx != 0.0f || localDy != 0.0f) {
			anyTranslate = true;
			dx += localDx;
			dy += localDy;
		}

		if (id < 0) break;
		id = n.parent;
		if (id < 0 || id >= count) break;
	}

	if (!anyTranslate) return false;
	if (outX) *outX = dx;
	if (outY) *outY = dy;
	return true;
}

inline int translateCoord(int value, float delta)
{
	return static_cast<int>(std::lroundf(static_cast<float>(value) + delta));
}

uint8_t combineAlpha(uint8_t parentAlpha, uint8_t localAlpha)
{
	return static_cast<uint8_t>((static_cast<int>(parentAlpha) * static_cast<int>(localAlpha) + 127) / 255);
}

void appendAlphaCommand(uint8_t alpha, int bx, int by, int bw, int bh)
{
	DisplayCommand *cmd = DisplayList::instance().append();
	if (!cmd) return;
	cmd->type = DisplayCommandType::SetAlpha;
	cmd->bx = bx; cmd->by = by; cmd->bw = bw; cmd->bh = bh;
	cmd->alpha.alpha = alpha;
	cmd->alpha.recordParentAlpha = alpha;
	cmd->alpha.nodeId = -1;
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

int alignedOffset(int textAlign, int containerWidth, int lineWidth)
{
	int offset = 0;
	if (textAlign == 1) offset = (containerWidth - lineWidth) / 2;
	else if (textAlign == 2) offset = containerWidth - lineWidth;
	return offset < 0 ? 0 : offset;
}

inline bool isAsciiWordChar(unsigned char c)
{
	return std::isalnum(c) != 0;
}

int nextUtf8Codepoint(const char *&p)
{
	const unsigned char c0 = static_cast<unsigned char>(*p++);
	if (c0 < 0x80) return c0;

	const auto isContinuation = [](unsigned char c) {
		return (c & 0xc0) == 0x80;
	};
	if ((c0 & 0xe0) == 0xc0) {
		const unsigned char c1 = static_cast<unsigned char>(*p);
		if (c1 && isContinuation(c1)) {
			++p;
			return ((c0 & 0x1f) << 6) | (c1 & 0x3f);
		}
		return c0;
	}
	if ((c0 & 0xf0) == 0xe0) {
		const unsigned char c1 = static_cast<unsigned char>(p[0]);
		const unsigned char c2 = static_cast<unsigned char>(p[1]);
		if (c1 && c2 && isContinuation(c1) && isContinuation(c2)) {
			p += 2;
			return ((c0 & 0x0f) << 12) | ((c1 & 0x3f) << 6) | (c2 & 0x3f);
		}
		return c0;
	}
	if ((c0 & 0xf8) == 0xf0) {
		const unsigned char c1 = static_cast<unsigned char>(p[0]);
		const unsigned char c2 = static_cast<unsigned char>(p[1]);
		const unsigned char c3 = static_cast<unsigned char>(p[2]);
		if (c1 && c2 && c3 && isContinuation(c1) && isContinuation(c2) && isContinuation(c3)) {
			p += 3;
			return ((c0 & 0x07) << 18) | ((c1 & 0x3f) << 12) | ((c2 & 0x3f) << 6) | (c3 & 0x3f);
		}
	}
	return c0;
}

struct WrappedLine {
	int renderBytes = 0;
	int consumedBytes = 0;
	int width = 0;

};

inline bool isWrappingSpace(int cp)
{
	// NBSP deliberately is not included: it is a word-joining space.
	return cp == ' ' || cp == '\t' || cp == '\r' || cp == '\f';
}

inline bool canBreakAfter(int cp)
{
	return cp == '-' || cp == '/' || cp == 0x2010 || cp == 0x2013 || cp == 0x2014;
}

int followingTextCodepoint(const char *text)
{
	if (!text || !*text || *text == '\n') return 0;
	return nextUtf8Codepoint(text);
}

// CSS white-space: normal/pre-line line breaking for the embedded renderer.
// Break at legal word boundaries. An unbreakable word can overflow the line;
// normal wrapping must never manufacture a break inside that word.
// `consumedBytes` includes discarded wrapping spaces or an explicit newline,
// while `renderBytes` contains only the visible run.
template <typename AdvanceForCodepoint>
WrappedLine nextWrappedLine(const char *text, int maxWidth, AdvanceForCodepoint advanceForCodepoint)
{
	WrappedLine line{};
	if (!text || !*text) return line;
	if (maxWidth <= 0) maxWidth = 32767;

	const char *p = text;
	int width = 0;
	int bytes = 0;
	int breakRenderBytes = -1;
	int breakConsumedBytes = -1;
	int breakWidth = 0;
	bool extendingSpaceBreak = false;
	int previousCodepoint = 0;
	int previousAdvance = 0;

	while (*p)
	{
		const char *glyphStart = p;
		const int cp = nextUtf8Codepoint(p);
		const int glyphBytes = static_cast<int>(p - glyphStart);
		if (cp == '\n')
		{
			line.renderBytes = bytes;
			line.consumedBytes = bytes + glyphBytes;
			line.width = width;
			return line;
		}

		const int advance = advanceForCodepoint(cp, followingTextCodepoint(p));
		// A collapsible space at the end of a line HANGS: CSS trims it when the
		// line is positioned, so it never overflows and never forces the break
		// itself. Letting it break the line makes this wrapper non-idempotent —
		// re-wrapping a run at the max line width it just produced pushes the
		// last word off that line (its width is exactly maxWidth, so the space
		// behind it "overflows"). Layout depends on idempotence: TextRenderer::
		// layout stores the measured max line width as layout.width and the
		// renderer re-wraps the run at that width, so a disagreement drew one
		// more line than the box was tall and the run overlapped its next
		// sibling (typography's specimen paragraphs).
		// Leading collapsible spaces cannot be an empty soft-wrapped line.
		if (!isWrappingSpace(cp) && width + advance > maxWidth && bytes > 0 && breakRenderBytes > 0)
		{
			line.renderBytes = breakRenderBytes;
			line.consumedBytes = breakConsumedBytes;
			line.width = breakWidth;
			return line;
		}

		const int widthBefore = width;
		const int bytesBefore = bytes;
		width += advance;
		bytes += glyphBytes;

		if (isWrappingSpace(cp))
		{
			if (!extendingSpaceBreak)
			{
				breakRenderBytes = bytesBefore;
				breakWidth =
					widthBefore + (previousCodepoint ? advanceForCodepoint(previousCodepoint, 0) - previousAdvance : 0);
			}
			breakConsumedBytes = bytes;
			extendingSpaceBreak = true;
		}
		else
		{
			extendingSpaceBreak = false;
			if (canBreakAfter(cp))
			{
				breakRenderBytes = bytes;
				breakConsumedBytes = bytes;
				breakWidth = width + advanceForCodepoint(cp, 0) - advance;
			}
		}
		previousCodepoint = cp;
		previousAdvance = advance;
	}

	line.renderBytes = bytes;
	line.consumedBytes = bytes;
	line.width = width;
	return line;
}

void appendUtf8(std::string &out, int cp)
{
	if (cp < 0) return;
	if (cp <= 0x7f) {
		out.push_back(static_cast<char>(cp));
	} else if (cp <= 0x7ff) {
		out.push_back(static_cast<char>(0xc0 | ((cp >> 6) & 0x1f)));
		out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
	} else if (cp <= 0xffff) {
		out.push_back(static_cast<char>(0xe0 | ((cp >> 12) & 0x0f)));
		out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
		out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
	} else if (cp <= 0x10ffff) {
		out.push_back(static_cast<char>(0xf0 | ((cp >> 18) & 0x07)));
		out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
		out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
		out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
	}
}

int transformedTextCodepoint(int cp, int textTransform, bool &wordStart)
{
	if (cp < 0 || cp > 0x7f) {
		if (textTransform == 3) wordStart = true;
		return cp;
	}
	const unsigned char uc = static_cast<unsigned char>(cp);
	if (textTransform == 1) return static_cast<char>(std::toupper(uc));
	if (textTransform == 2) return static_cast<char>(std::tolower(uc));
	if (textTransform == 3) {
		if (!isAsciiWordChar(uc)) {
			wordStart = true;
			return cp;
		}
		const int out = wordStart
		    ? std::toupper(uc)
		    : std::tolower(uc);
		wordStart = false;
		return out;
	}
	return cp;
}

std::string transformedTextCopy(const char *text, int textTransform)
{
	std::string out;
	if (!text || !text[0] || textTransform == 0) return out;
	out.reserve(std::strlen(text));
	bool wordStart = true;
	for (const char *p = text; *p;) {
		const int cp = nextUtf8Codepoint(p);
		appendUtf8(out, transformedTextCodepoint(cp, textTransform, wordStart));
	}
	return out;
}

inline bool collapsesWhiteSpace(int whiteSpace)
{
	// normal, nowrap and pre-line collapse spaces; pre and pre-wrap keep them.
	return whiteSpace == 0 || whiteSpace == 1 || whiteSpace == 4;
}

inline int saturatedTextBytes(std::size_t bytes)
{
	return bytes > 65535 ? 65535 : static_cast<int>(bytes);
}

// `collapsible` is hasCollapsibleWhitespace() of `text`: NodeText::collapsible
// for a node's own text, computed by the caller for other text, false for text
// already normalized. It stands in for the strpbrk and strstr scan this
// function made on every measure and draw.
const char *textWithTransform(const char *text, int textTransform, std::string &storage, int whiteSpace, bool collapsible)
{
	// Perform CSS segment-break/space collapsing identically in measurement
	// and painting, while retaining the authored Node::text for later mutation.
	// Edge trimming belongs to line layout, not to individual inline runs.
	if (text && collapsible && collapsesWhiteSpace(whiteSpace)) {
		std::string normalized;
		normalized.reserve(std::strlen(text));
		bool space = false;
		for (const char *p = text; *p; ++p) {
			char c = *p;
			if (c == '\r') { if (p[1] == '\n') ++p; c = '\n'; }
			if (whiteSpace == 4 && (c == '\n' || c == '\f')) {
				if (!normalized.empty() && normalized.back() == ' ') normalized.pop_back();
				normalized += '\n';
				space = true;
			} else if (c == ' ' || c == '\t' || c == '\n' || c == '\f') {
				if (!space) normalized += ' ';
				space = true;
			} else {
				normalized += c;
				space = false;
			}
		}
		storage = textTransform ? transformedTextCopy(normalized.c_str(), textTransform) : std::move(normalized);
		return storage.c_str();
	}
	if (!text || textTransform == 0) return text;
	storage = transformedTextCopy(text, textTransform);
	return storage.c_str();
}

// A node's own text, normalized and transformed as its style says.
const char *textForNode(const Node &node, std::string &storage)
{
	return textWithTransform(node.text.c_str(), node.computedStyle().text_transform, storage, node.computedStyle().white_space, node.text.collapsible());
}

struct TextMeasure {
	int width = 0;
	int height = 0;
};

struct TextLayoutMeasure {
	int width = 0;
	int height = 0;
};

#ifdef GEA_EMBEDDED_HAS_GENERATED_FONTS
// The width a line aligns to its end edge with. Each glyph advance is rounded
// to a whole pixel; where that loses width, the last glyph's ink would stand
// past the edge that browsers, placing text at fractional positions, keep it
// inside. The line then aligns by its exact width.
int endAlignedWidth(const gea::framework::graphics::RasterizedFont &font, const char *text, int bytes, int width)
{
	int rounded = 0;
	int exact16 = 0;
	const char *p = text;
	const char *end = text + bytes;
	while (p < end && *p) {
		const int cp = nextUtf8Codepoint(p);
		const int next = p < end ? followingTextCodepoint(p) : 0;
		rounded += font.advance(cp, next);
		exact16 += font.advance16(cp, next);
	}
	const int extra = ((exact16 + 15) >> 4) - rounded;
	return extra > 0 ? width + extra : width;
}

bool rasterizedTextInkBounds(const char *text,
                             int maxWidth,
                             int textAlign,
                             int containerWidth,
                             int fontId,
                             int fontSize,
                             int lineHeight,
                             int *outX0,
                             int *outY0,
                             int *outX1,
                             int *outY1, int fontWeight = 400, int fontStretch = 1000)
{
	if (!text || !text[0] || !outX0 || !outY0 || !outX1 || !outY1) return false;
	gea::framework::graphics::RasterizedFont font =
	    gea::framework::graphics::FontRegistry::rasterizedFamily(fontId, fontSize, fontWeight, fontStretch);
	if (!font.valid()) return false;
	if (maxWidth <= 0) maxWidth = 32767;

	const int fontLineHeight = font.lineHeight();
	const int lineAdvance = lineHeight > 0 ? lineHeight : fontLineHeight;
	const int lineBoxOffset = lineHeight > 0 ? (lineAdvance - fontLineHeight) / 2 : 0;
	bool any = false;
	int bx0 = 0;
	int by0 = 0;
	int bx1 = -1;
	int by1 = -1;
	const char *lineStart = text;
	int penY = 0;
	while (*lineStart) {
		const WrappedLine line =
			nextWrappedLine(lineStart, maxWidth, [&](int cp, int nextCp) { return font.advance(cp, nextCp); });

		int penX = alignedOffset(textAlign, containerWidth,
		                         textAlign == 2 ? endAlignedWidth(font, lineStart, line.renderBytes, line.width) : line.width);
		const int lineY = penY + lineBoxOffset;
		const char *glyphPtr = lineStart;
		int consumed = 0;
		while (consumed < line.renderBytes) {
			const char *glyphStart = glyphPtr;
			const int cp = nextUtf8Codepoint(glyphPtr);
			consumed += static_cast<int>(glyphPtr - glyphStart);
			gea::framework::graphics::Glyph glyph{};
			if (!font.glyph(cp, &glyph))
			{
				penX += font.advance(cp, consumed < line.renderBytes ? followingTextCodepoint(glyphPtr) : 0);
				continue;
			}
			const int gx0 = penX + glyph.bearingX;
			const int gy0 = lineY + font.ascender() - glyph.bearingY;
			const int gx1 = gx0 + glyph.width - 1;
			const int gy1 = gy0 + glyph.height - 1;
			if (!any) {
				bx0 = gx0;
				by0 = gy0;
				bx1 = gx1;
				by1 = gy1;
				any = true;
			} else {
				if (gx0 < bx0) bx0 = gx0;
				if (gy0 < by0) by0 = gy0;
				if (gx1 > bx1) bx1 = gx1;
				if (gy1 > by1) by1 = gy1;
			}
			penX += font.advance(cp, consumed < line.renderBytes ? followingTextCodepoint(glyphPtr) : 0);
		}

		lineStart += line.consumedBytes;
		penY += lineAdvance;
	}
	if (!any) return false;
	*outX0 = bx0;
	*outY0 = by0;
	*outX1 = bx1;
	*outY1 = by1;
	return true;
}

// The vertical ink extent of a FONT: how far above the baseline its tallest
// glyph reaches and how far below its deepest one does. Every run drawn in this
// font shares these two numbers, which is the whole point — see the comment on
// rasterizedSingleLineInkCenterOffsetY.
//
// Probed through Font::glyph rather than read out of RasterizedFontData::glyphs
// so a runtime-rasterized font fills its metrics on demand exactly as a paint
// would. ASCII is the alphabet that decides it: a cap and a descender are all
// the extremes are, and a font whose Latin letters fit its own ascender and
// descender is every font we ship.
struct FontInkExtent {
	int above = 0;  // rows of ink above the baseline
	int below = 0;  // rows of ink below it
	bool valid = false;
};

FontInkExtent rasterizedFontInkExtent(const gea::framework::graphics::RasterizedFont &font)
{
	// Paint calls this per text node per frame; the answer is a constant of the
	// font, so a handful of entries keyed on the font data pointer keeps the
	// 95-glyph probe off the frame.
	struct Entry {
		const gea::framework::graphics::RasterizedFontData *key = nullptr;
		FontInkExtent extent{};
	};
	static Entry cache[8];
	static int next = 0;

	const gea::framework::graphics::RasterizedFontData *key = font.data();
	if (!key) return {};
	for (const Entry &entry : cache)
		if (entry.key == key) return entry.extent;

	FontInkExtent extent{};
	for (int cp = 0x21; cp <= 0x7e; ++cp) {
		gea::framework::graphics::Glyph glyph{};
		if (!font.glyph(cp, &glyph) || glyph.width <= 0 || glyph.height <= 0) continue;
		const int above = glyph.bearingY;
		const int below = glyph.height - glyph.bearingY;
		if (!extent.valid || above > extent.above) extent.above = above;
		if (!extent.valid || below > extent.below) extent.below = below;
		extent.valid = true;
	}
	if (!extent.valid) return extent;

	cache[next].key = key;
	cache[next].extent = extent;
	next = (next + 1) % static_cast<int>(sizeof(cache) / sizeof(cache[0]));
	return extent;
}

// How far to move a single-line run so its ink sits centred in the line box.
//
// Centred on the FONT's ink, never on the run's own. Centring each run on the
// glyphs it happens to contain gives every string its own baseline: "Comp" and
// "Delay" carry a descender, so their ink box is taller and its centre sits
// lower relative to the baseline, and centring it lifts them; "Gate", "Drive"
// and "Mod" have none and stay put. Side by side in a row — a pedal chain, a
// tab bar, a table header — that reads as a two-pixel stagger with no cause the
// author can see, because the text is identically styled and only the letters
// differ. Text sits on a baseline; a baseline is a property of the font and the
// line box, not of the word.
//
// What the font-wide box keeps is the reason ink centring exists at all: a
// font's ascender and descender metrics carry padding that its glyphs never
// reach, so centring by metrics leaves the text visibly high in a tight box.
// The tallest ink the font can draw is still ink, so the run is still optically
// centred — it is just centred on the same thing every other run in that font
// is.
//
// The box ends AT the baseline: a descender hangs out of it. Most of what a UI
// writes — "SD card", "Gate", "1 / 3" — never reaches into the descender space,
// so reserving it inside the centred box lifts those lines by half a descender,
// and against a row's own edges that reads as text sitting too high. What the
// eye centres is the block of caps and x-heights standing on the baseline; the
// tail of a "p" is overhang, not mass. Trimming the box at the baseline is what
// a designer means by optically centred, and it costs nothing in consistency —
// the box is still the font's, so every run in it still shares one baseline.
//
// Except where there is no room: in a box no taller than the font's whole ink,
// pushing down by half a descender would only push the descenders out of the
// box and clip them, so the offset is clamped to keep all of the ink inside.
int rasterizedSingleLineInkCenterOffsetY(const char *text,
                                         int /*textAlign*/,
                                         int /*containerWidth*/,
                                         int fontId,
                                         int fontSize,
                                         int lineHeight, int fontWeight = 400, int fontStretch = 1000)
{
	if (!text || !text[0] || std::strchr(text, '\n')) return 0;
	gea::framework::graphics::RasterizedFont font =
	    gea::framework::graphics::FontRegistry::rasterizedFamily(fontId, fontSize, fontWeight, fontStretch);
	if (!font.valid()) return 0;

	const FontInkExtent ink = rasterizedFontInkExtent(font);
	if (!ink.valid) return 0;

	const int fontLineHeight = font.lineHeight();
	const int lineAdvance = lineHeight > 0 ? lineHeight : fontLineHeight;
	const int lineBoxOffset = lineHeight > 0 ? (lineAdvance - fontLineHeight) / 2 : 0;
	const int baseline = lineBoxOffset + font.ascender();
	const int iy0 = baseline - ink.above;
	const int offset = roundedHalf((lineAdvance - 1) - (iy0 + baseline - 1));

	const int lowest = baseline + ink.below - 1;
	if (lowest + offset > lineAdvance - 1) return std::max((lineAdvance - 1) - lowest, -iy0);
	if (iy0 + offset < 0) return -iy0;
	return offset;
}

bool recordProjectedRasterText(const Node &node, const char *text, uint8_t /*parentAlpha*/, int tx, int ty, int tw)
{
	if (node.computedStyle().font_id < 0 || std::strchr(text, '\n')) return false;
	const int fontSize = node.computedStyle().font_size > 0 ? node.computedStyle().font_size : kBitmapFontHeight;
	gea::framework::graphics::RasterizedFont font =
	    gea::framework::graphics::FontRegistry::rasterizedFamily(node.computedStyle().font_id, fontSize, node.computedStyle().font_weight, node.computedStyle().font_stretch);
	if (!font.valid()) return false;

	int lineWidth = 0;
	for (const char *p = text; *p;) {
		const int cp = nextUtf8Codepoint(p);
		lineWidth += font.advance(cp, followingTextCodepoint(p));
	}

	int bx0, by0, bx1, by1;
	ViewRenderer::transformedBounds(node, false, &bx0, &by0, &bx1, &by1);

 if (lineWidth <= 0) return true;

	const int fontLineHeight = font.lineHeight();
	const int lineAdvance = node.computedStyle().line_height > 0 ? node.computedStyle().line_height : fontLineHeight;
	const int lineBoxOffset = node.computedStyle().line_height > 0 ? (lineAdvance - fontLineHeight) / 2 : 0;
	const int srcX = tx + alignedOffset(LayoutEngine::physicalTextAlign(node), tw, lineWidth);
	const int srcY = ty + lineBoxOffset;
	const int srcW = lineWidth;
	const int srcH = fontLineHeight;
	if (srcW <= 0 || srcH <= 0) return false;

	int16_t xs[4], ys[4];
	ViewRenderer::transformedRectCorners(node, false, srcX, srcY, srcW, srcH, xs, ys);
	boundsFromCorners(xs, ys, &bx0, &by0, &bx1, &by1);

	DisplayCommand *cmd = DisplayList::instance().append();
	if (!cmd) return false;
	cmd->type = DisplayCommandType::DrawProjectedText;
	cmd->bx = bx0;
	cmd->by = by0;
	cmd->bw = bx1 - bx0 + 1;
	cmd->bh = by1 - by0 + 1;
	cmd->projectedText.text = node.text.c_str();
	cmd->projectedText.srcX = srcX;
	cmd->projectedText.srcY = srcY;
	cmd->projectedText.srcW = srcW;
	cmd->projectedText.srcH = srcH;
	cmd->projectedText.x0 = xs[0];
	cmd->projectedText.y0 = ys[0];
	cmd->projectedText.x1 = xs[1];
	cmd->projectedText.y1 = ys[1];
	cmd->projectedText.x2 = xs[2];
	cmd->projectedText.y2 = ys[2];
	cmd->projectedText.x3 = xs[3];
	cmd->projectedText.y3 = ys[3];
	cmd->projectedText.fontId = node.computedStyle().font_id;
	cmd->projectedText.fontSize = fontSize;
	cmd->projectedText.fontWeight=node.computedStyle().font_weight;cmd->projectedText.fontStretch=node.computedStyle().font_stretch;
	cmd->projectedText.color = glyphFillColor(node.computedStyle());
	cmd->projectedText.alpha = glyphFillAlpha(node.computedStyle());
	cmd->projectedText.textTransform = node.computedStyle().text_transform;
	cmd->projectedText.whiteSpace = node.computedStyle().white_space;
	// Flattened ancestor groups are culled by the recorder for every paint type.
	// This command's flag describes only its own face in a preserve-3d group.
	cmd->projectedText.backfaceHidden = node.computedStyle().backface_hidden ? 1 : 0;
	return true;
}
#endif

// Host-overridable text measurement hook. Platforms that render text through
// their own typesetter (e.g. macOS via NSTextField + CoreText) need the
// framework's layout sizes to match what the host will actually draw, not the
// framework's bitmap-font fallback. A platform that wants to take over
// measurement defines this symbol to return true and fill *outW/*outH; the
// default weak no-op returns false and lets the bitmap/rasterized paths run.
extern "C" __attribute__((weak)) bool gea_host_measure_text(const char *text,
                                                            int maxWidth,
                                                            int fontId,
                                                            int fontSize,
                                                            int *outWidth,
                                                            int *outHeight);
extern "C" __attribute__((weak)) bool gea_host_measure_text_with_line_height(const char *text,
                                                                             int maxWidth,
                                                                             int fontId,
                                                                             int fontSize,
                                                                             int lineHeight,
                                                                             int *outWidth,
                                                                             int *outHeight);
extern "C" __attribute__((weak)) bool gea_host_measure_text_with_style(const char *text,
                                                                       int maxWidth,
                                                                       int fontId,
                                                                       int fontSize,
                                                                       int fontWeight,
                                                                       int lineHeight,
                                                                       int *outWidth,
                                                                       int *outHeight);
extern "C" __attribute__((weak)) bool gea_host_measure_text(const char *,
                                                            int,
                                                            int,
                                                            int,
                                                            int *,
                                                            int *)
{
	return false;
}
extern "C" __attribute__((weak)) bool gea_host_measure_text_with_line_height(const char *,
                                                                             int,
                                                                             int,
                                                                             int,
                                                                             int,
                                                                             int *,
                                                                             int *)
{
	return false;
}
extern "C" __attribute__((weak)) bool gea_host_measure_text_with_style(const char *,
                                                                       int,
                                                                       int,
                                                                       int,
                                                                       int,
                                                                       int,
                                                                       int *,
                                                                       int *)
{
	return false;
}

extern "C" __attribute__((weak)) bool gea_host_measure_text_with_variations(const char *, int, int, int, int, int, int, int *, int *) { return false; }
// CSS letter-spacing, in hundredths of a layout pixel added after every
// character. Only a host that also DRAWS the spacing defines this; the others
// measure without it, which is what they paint. The software (rasterized /
// bitmap) text path draws without letter-spacing and measures the same way.
extern "C" __attribute__((weak)) bool gea_host_measure_text_with_spacing(const char *, int, int, int, int, int, int, int, int *, int *) { return false; }

class TextMetrics {
public:
	static TextMeasure measure(const char *text, int maxWidth, int fontId, int fontSize, int lineHeight = 0, int fontWeight = 400, int fontStretch = 1000, int letterSpacing = 0)
	{
		// Give the host first crack — when it returns true we trust its
		// measurement absolutely, even if the values look surprising next to
		// the bitmap fallback (e.g. macOS reports actual CoreText-laid-out
		// widths which include kerning while the bitmap path would be a
		// crude advance sum).
		{
			int hw = 0;
			int hh = 0;
			if ((letterSpacing != 0 &&
			     gea_host_measure_text_with_spacing(text, maxWidth, fontId, fontSize, fontWeight, fontStretch, lineHeight, letterSpacing, &hw, &hh)) ||
			    gea_host_measure_text_with_variations(text, maxWidth, fontId, fontSize, fontWeight, fontStretch, lineHeight, &hw, &hh) ||
			    gea_host_measure_text_with_style(text, maxWidth, fontId, fontSize, fontWeight, lineHeight, &hw, &hh) ||
			    gea_host_measure_text_with_line_height(text, maxWidth, fontId, fontSize, lineHeight, &hw, &hh) ||
			    gea_host_measure_text(text, maxWidth, fontId, fontSize, &hw, &hh)) {
				TextMeasure m;
				m.width = hw;
				m.height = hh;
				return m;
			}
		}
#ifdef GEA_EMBEDDED_HAS_GENERATED_FONTS
		if (fontId >= 0) {
			const TextMeasure measured = measureRasterized(text, maxWidth, fontId, fontSize, lineHeight, fontWeight, fontStretch);
			if (!text || !text[0] || measured.height > 0) return measured;
		}
#else
		(void)fontId;
#endif
		const float scale = fontSize > 0 ? static_cast<float>(fontSize) / kBitmapFontHeight : 1.0f;
		return measureBitmap(text, maxWidth, scale, lineHeight);
	}

	static TextMeasure measureBitmap(const char *text, int maxWidth, float scale, int lineHeight = 0)
	{
		TextMeasure result{};
		if (!text || !text[0]) return result;

		int glyphWidth = static_cast<int>(kBitmapFontWidth * scale + 0.5f);
		int glyphHeight = static_cast<int>(kBitmapFontHeight * scale + 0.5f);
		if (glyphWidth < 1) glyphWidth = 1;
		if (glyphHeight < 1) glyphHeight = 1;
		const int lineAdvance = lineHeight > 0 ? lineHeight : glyphHeight;

		int maxLineWidth = 0;
		int lines = 1;
		if (maxWidth <= 0) maxWidth = 32767;
		const char *lineStart = text;
		while (*lineStart) {
			const WrappedLine line = nextWrappedLine(lineStart, maxWidth, [&](int, int) { return glyphWidth; });
			if (line.width > maxLineWidth) maxLineWidth = line.width;
			lineStart += line.consumedBytes;
			if (*lineStart) lines++;
		}
		result.width = maxLineWidth;
		result.height = lines * lineAdvance;
		return result;
	}

#ifdef GEA_EMBEDDED_HAS_GENERATED_FONTS
	static TextMeasure measureRasterized(const char *text, int maxWidth, int fontId, int fontSize, int lineHeight = 0, int fontWeight = 400, int fontStretch = 1000)
	{
		TextMeasure result{};
		if (!text || !text[0]) return result;

		gea::framework::graphics::RasterizedFont font = gea::framework::graphics::FontRegistry::rasterizedFamily(fontId, fontSize, fontWeight, fontStretch);
		if (!font.valid()) return result;
		const int lineAdvance = lineHeight > 0 ? lineHeight : font.lineHeight();

		int maxLineWidth = 0;
		int lines = 1;
		if (maxWidth <= 0) maxWidth = 32767;
		const char *lineStart = text;
		while (*lineStart) {
			const WrappedLine line =
				nextWrappedLine(lineStart, maxWidth, [&](int cp, int nextCp) { return font.advance(cp, nextCp); });
			if (line.width > maxLineWidth) maxLineWidth = line.width;
			lineStart += line.consumedBytes;
			if (*lineStart) lines++;
		}
		result.width = maxLineWidth;
		result.height = lines * lineAdvance;
		return result;
	}
#endif
};

// Per-codepoint advances for one node, taken from exactly the source the DRAW
// path wraps with: the rasterized atlas when the family resolves, the fixed-cell
// bitmap font otherwise. Inline fragmentation must agree with the drawer glyph
// for glyph — a wrapper that disagrees with the one that paints puts a line
// where the box has no room for it.
struct GlyphAdvanceSource {
	bool valid = false;
	int lineAdvance = 0;
#ifdef GEA_EMBEDDED_HAS_GENERATED_FONTS
	bool rasterized = false;
	gea::framework::graphics::RasterizedFont font{};
#endif
	int glyphWidth = 0;

	int operator()(int cp, int nextCp = 0) const
	{
#ifdef GEA_EMBEDDED_HAS_GENERATED_FONTS
		if (rasterized) {
			return font.advance(cp, nextCp);
		}
#else
		(void)cp;
		(void)nextCp;
#endif
		return glyphWidth;
	}
};

GlyphAdvanceSource advanceSourceForNode(const Node &node)
{
	GlyphAdvanceSource src;
	const int fontSize = node.computedStyle().font_size > 0 ? node.computedStyle().font_size : kBitmapFontHeight;
#ifdef GEA_EMBEDDED_HAS_GENERATED_FONTS
	if (node.computedStyle().font_id >= 0) {
		src.font = gea::framework::graphics::FontRegistry::rasterizedFamily(node.computedStyle().font_id, fontSize, node.computedStyle().font_weight, node.computedStyle().font_stretch);
		if (src.font.valid()) {
			src.rasterized = true;
			src.valid = true;
			src.lineAdvance = node.computedStyle().line_height > 0 ? node.computedStyle().line_height : src.font.lineHeight();
			return src;
		}
	}
#endif
	const float scale = static_cast<float>(fontSize) / kBitmapFontHeight;
	src.glyphWidth = static_cast<int>(kBitmapFontWidth * scale + 0.5f);
	if (src.glyphWidth < 1) src.glyphWidth = 1;
	int glyphHeight = static_cast<int>(kBitmapFontHeight * scale + 0.5f);
	if (glyphHeight < 1) glyphHeight = 1;
	src.lineAdvance = node.computedStyle().line_height > 0 ? node.computedStyle().line_height : glyphHeight;
	src.valid = true;
	return src;
}

// Bytes of collapsible whitespace at the head of `text`. CSS removes them when
// they fall at the start of a line box.
int leadingCollapsibleBytes(const char *text)
{
	const char *p = text;
	while (*p) {
		const char *glyphStart = p;
		const char *probe = p;
		const int cp = nextUtf8Codepoint(probe);
		if (!isWrappingSpace(cp)) return static_cast<int>(glyphStart - text);
		p = probe;
	}
	return static_cast<int>(p - text);
}

TextLayoutMeasure measureTextLayoutForNode(const Node &node, int contentWidth)
{
	if (contentWidth < 0) contentWidth = 0;
	std::string transformed;
	const char *measureText = textForNode(node, transformed);
	// white-space: nowrap lays the run out as a single line — measure against an
	// unbounded width so the content box sizes to the full text (then max-width /
	// the parent box clamps it). Drawing truncates/ellipsizes the overflow.
	const int measureWidth = (node.computedStyle().white_space == 1 || node.computedStyle().white_space == 2) ? 32767 : contentWidth;
	const TextMeasure measured = TextMetrics::measure(measureText,
	                                                  measureWidth,
	                                                  node.computedStyle().font_id,
	                                                  node.computedStyle().font_size,
	                                                  node.computedStyle().line_height,
	                                                  node.computedStyle().font_weight, node.computedStyle().font_stretch,
	                                                  node.computedStyle().letter_spacing);
	TextLayoutMeasure out;
	out.width = measured.width + boxInset(node.computedStyle(), 1) + boxInset(node.computedStyle(), 3);
	out.height = measured.height + boxInset(node.computedStyle(), 0) + boxInset(node.computedStyle(), 2);
	if (node.computedStyle().width != kUnset) out.width = contentSizeToBorderSize(node.computedStyle(), node.computedStyle().width, true);
	else if ((node.computedStyle().width_percent != kUnset || node.computedStyle().width_expression >= 0) && node.layout.width > 0) out.width = node.layout.width;
	if (node.computedStyle().height != kUnset) out.height = contentSizeToBorderSize(node.computedStyle(), node.computedStyle().height, false);
	else if ((node.computedStyle().height_percent != kUnset || node.computedStyle().height_expression >= 0) && node.layout.height > 0) out.height = node.layout.height;
	out.width = clampBorderBoxSize(node.computedStyle(), out.width, true);
	out.height = clampBorderBoxSize(node.computedStyle(), out.height, false);
	return out;
}

// `text` is measured in the node's style and need not be the node's own;
// `collapsible` as for textWithTransform.
int measureSingleLineTextWidthForNode(const Node &node, const char *text, bool collapsible)
{
	if (!text || !text[0]) return 0;
	std::string transformed;
	const char *measureText = textWithTransform(text, node.computedStyle().text_transform, transformed, node.computedStyle().white_space, collapsible);
	return TextMetrics::measure(measureText,
	                            32767,
	                            node.computedStyle().font_id,
	                            node.computedStyle().font_size,
	                            node.computedStyle().line_height,
	                            node.computedStyle().font_weight, node.computedStyle().font_stretch,
	                            node.computedStyle().letter_spacing).width;
}

struct TextCoverageSink {
	int screenY = 0;
	int screenX = 0;
	int width = 0;
	int clipX0 = 0;
	int clipY0 = 0;
	int clipX1 = -1;
	int clipY1 = -1;
	std::uint8_t *coverage = nullptr;

	void add(int x, int y, std::uint8_t value) const
	{
		if (!coverage || value == 0 || y != screenY || y < clipY0 || y > clipY1 ||
		    x < screenX || x >= screenX + width || x < clipX0 || x > clipX1) return;
		auto &dst = coverage[x - screenX];
		if (value > dst) dst = value;
	}
};

static void drawStyledTextFontFamily(const char *text,int x,int y,gea::framework::graphics::pixel::native_t color,int family,int size,int weight=400,int stretch=1000) {
#if GEA_EMBEDDED_TTF_FREETYPE
 gea::platform::display::Display::drawTextFontFamily(text,x,y,color,family,size,weight,stretch);
#else
 (void)weight;(void)stretch;gea::platform::display::Display::drawTextFontFamily(text,x,y,color,family,size);
#endif
}

#ifdef GEA_EMBEDDED_HAS_GENERATED_FONTS
// The line breaks of a wrapped run, from gLineBreakCache: filled on a miss, so
// whoever asks first (the per-line background in TextRenderer::record, or the
// draw) breaks the run and the other reuses it. Null when the run has more
// lines than an entry holds.
LineBreakCacheEntry *cachedLineBreaks(const char *text, int textBytes, int maxWidth, int firstLineIndent, int fontId, int fontSize, int lineAdvance,
                                      int fontWeight, int fontStretch, const gea::framework::graphics::RasterizedFont &font)
{
	(void)fontWeight;
	(void)fontStretch;
	const auto lineBudget_ = [&](int li) {
		const int budget = li == 0 ? maxWidth - firstLineIndent : maxWidth;
		return budget < 1 ? 1 : budget;
	};
	const std::uint32_t hash = hashTextEnds(text, textBytes);
	const int slot = lineBreakCacheSlot(text, maxWidth);
	LineBreakCacheEntry &entry = gLineBreakCache[slot];
	const bool cacheHit =
		entry.textPtr == text &&
		entry.textHash == hash &&
		entry.maxWidth == maxWidth &&
		entry.firstLineIndent == firstLineIndent &&
		entry.fontId == fontId &&
		entry.fontSize == fontSize &&
#if GEA_CSS_FONT_STRETCH
		entry.fontWeight==fontWeight && entry.fontStretch==fontStretch &&
#endif
		entry.lineHeight == lineAdvance;

	if (!cacheHit) {
		entry.textPtr = text;
		entry.textHash = hash;
		entry.maxWidth = maxWidth;
		entry.firstLineIndent = firstLineIndent;
		entry.fontId = fontId;
		entry.fontSize = fontSize;
#if GEA_CSS_FONT_STRETCH
		entry.fontWeight=fontWeight;entry.fontStretch=fontStretch;
#endif
		entry.lineHeight = lineAdvance;
		entry.lineCount = 0;

		const char *p = text;
		while (*p && entry.lineCount < kMaxCachedLines) {
			const WrappedLine line = nextWrappedLine(p, lineBudget_(entry.lineCount),
													 [&](int cp, int nextCp) { return font.advance(cp, nextCp); });
			entry.renderBytes[entry.lineCount] = static_cast<std::uint16_t>(line.renderBytes > 65535 ? 65535 : line.renderBytes);
			entry.consumedBytes[entry.lineCount] = static_cast<std::uint16_t>(line.consumedBytes > 65535 ? 65535 : line.consumedBytes);
			entry.lineWidths[entry.lineCount] = static_cast<std::uint16_t>(line.width > 65535 ? 65535 : line.width);
			entry.lineCount++;
			p += line.consumedBytes;
		}
		// If we ran out of cache slots, mark invalid so we don't read junk.
		if (*p) {
			entry.textPtr = nullptr;  // invalidate; fall through to original loop
		}
	}
	return entry.textPtr == text ? &entry : nullptr;
}
#endif

class TextDrawer {
public:
	static void unionCoverageRow(const DisplayCommand &command, int screenY, int screenX,
	                             int width, std::uint8_t *outCoverage)
	{
		if (!outCoverage || width <= 0) return;
		if (command.textDecorationInk) {
			if (command.type != DisplayCommandType::FillRect) return;
			if (screenY < command.fill.y || screenY >= command.fill.y + command.fill.h) return;
			int clipX0, clipY0, clipX1, clipY1;
			gea::platform::display::Display::clip(&clipX0, &clipY0, &clipX1, &clipY1);
			if (screenY < clipY0 || screenY > clipY1) return;
			const int left = std::max({screenX, static_cast<int>(command.fill.x), clipX0});
			const int right = std::min({screenX + width, static_cast<int>(command.fill.x) + command.fill.w, clipX1 + 1});
			for (int x = left; x < right; ++x) outCoverage[x - screenX] = 255;
			return;
		}
		if (command.type != DisplayCommandType::DrawText) return;
		TextCoverageSink sink;
		sink.screenY = screenY;
		sink.screenX = screenX;
		sink.width = width;
		sink.coverage = outCoverage;
		drawWrapped(command, &sink, command.text.fontWeight, command.text.fontStretch);
	}

#ifdef GEA_EMBEDDED_HAS_GENERATED_FONTS
	static void rasterizedGlyphRun(const char *text, int x, int y, int fontId, int fontSize,
	                              const TextCoverageSink &sink, int fontWeight = 400, int fontStretch = 1000)
	{
		gea::framework::graphics::RasterizedFont font =
		    gea::framework::graphics::FontRegistry::rasterizedFamily(fontId, fontSize, fontWeight, fontStretch);
		if (!font.valid()) return;
		int penX = x;
		for (const char *p = text; p && *p;) {
			const int cp = nextUtf8Codepoint(p);
			gea::framework::graphics::Glyph glyph{};
			if (!font.glyph(cp, &glyph))
			{
				penX += font.advance(cp, followingTextCodepoint(p));
				continue;
			}
			const int gx = penX + glyph.bearingX;
			const int gy = y + font.ascender() - glyph.bearingY;
			const int row = sink.screenY - gy;
			if (row >= 0 && row < glyph.height)
				for (int col = 0; col < glyph.width; ++col)
					sink.add(gx + col, sink.screenY, font.coverage(glyph, row, col));
			penX += font.advance(cp, followingTextCodepoint(p));
		}
	}
#endif

	static void bitmapGlyphRun(const char *text, int x, int y, float scale,
	                           const TextCoverageSink &sink)
	{
		if (scale < 0.1f) scale = 1.0f;
		const int glyphWidth = std::max(1, static_cast<int>(kBitmapFontWidth * scale + 0.5f));
		const int glyphHeight = std::max(1, static_cast<int>(kBitmapFontHeight * scale + 0.5f));
		const int row = sink.screenY - y;
		if (row < 0 || row >= glyphHeight) return;
		const int srcRow = row * kBitmapFontHeight / glyphHeight;
		const auto &font = gea::framework::graphics::FontRegistry::bitmap8x16();
		int penX = x;
		for (const char *p = text; p && *p;) {
			const int cp = nextUtf8Codepoint(p);
			if (cp == '\n') { penX = x; continue; }
			gea::framework::graphics::Glyph glyph{};
			font.glyph(cp, &glyph);
			for (int col = 0; col < glyphWidth; ++col) {
				const int srcCol = col * kBitmapFontWidth / glyphWidth;
				sink.add(penX + col, sink.screenY, font.coverage(glyph, srcRow, srcCol));
			}
			penX += glyphWidth;
		}
	}

	// Paints a DrawText command, normalizing its authored text as layout did
	// when the command says white-space collapsing may change it.
	static void drawWrapped(const DisplayCommand &command, TextCoverageSink *coverageSink = nullptr, int fontWeight = 400, int fontStretch = 1000)
	{
		const char *text = command.text.text;
		if (!text || !text[0]) return;
		const int x = command.text.x, y = command.text.y;
		int maxWidth = command.text.maxWidth;
		const gea::framework::graphics::pixel::native_t color = command.text.color;
		const float scale = command.text.scale;
		const int textAlign = command.text.align, containerWidth = command.text.containerWidth, fontId = command.text.fontId;
		const int textTransform = command.text.textTransform, lineHeight = command.text.lineHeight, whiteSpace = command.text.whiteSpace;
		const int textOverflow = command.text.textOverflow, maxHeight = command.text.maxHeight, firstLineIndent = command.text.firstLineIndent;
		const int alignLast = command.text.alignLast, lineLimit = command.text.lineLimit, blockEllipsis = command.text.blockEllipsis;
		const int ellipsisWidth = command.text.ellipsisWidth, emphasis = command.text.emphasis;
		const gea::framework::graphics::pixel::native_t emphasisColor = command.text.emphasisColor;
		std::string transformed;
		text = textWithTransform(text, textTransform, transformed, whiteSpace, command.text.collapsible != 0);
		// Keys the line-break cache: the command's count for the authored text,
		// the copy's once it was normalized or transformed.
		const int textBytes = text == command.text.text ? command.text.textBytes : saturatedTextBytes(transformed.size());
		// Pre preserves forced breaks and paints every line without soft wrap.
		if (whiteSpace == 2) maxWidth = 32767;
		const BlockEllipsis ellipsis{blockEllipsis == kAutoBlockEllipsis ? "\xE2\x80\xA6" : blockEllipsis ? cssAtomText(static_cast<CssAtomId>(blockEllipsis)) : nullptr,
		                             &command.text.ellipsisStyle, blockEllipsis == kAutoBlockEllipsis, static_cast<int8_t>(whiteSpace), emphasisColor,
		                             ellipsisWidth, GEA_CSS_TEXT_EMPHASIS && (emphasis & 7) ? emphasis : 0};
		// The ellipsis line and emphasis marks go through the wrapped painters;
		// nowrap text is one line there.
		const bool lineExtras = ellipsis.text || ellipsis.emphasis;
		if (lineExtras && whiteSpace == 1) maxWidth = 32767;

		int clipX0;
		int clipY0;
		int clipX1;
		int clipY1;
		gea::platform::display::Display::clip(&clipX0, &clipY0, &clipX1, &clipY1);
		TextCoverageSink clippedSink;
		if (coverageSink) {
			clippedSink = *coverageSink;
			clippedSink.clipX0 = clipX0;
			clippedSink.clipY0 = clipY0;
			clippedSink.clipX1 = clipX1;
			clippedSink.clipY1 = clipY1;
			coverageSink = &clippedSink;
		}

		const bool noWrap = whiteSpace == 1 && !lineExtras;
		const bool overflowEllipsis = textOverflow == 1;
		// A nowrap run is one line, so only a paragraph end can realign it.
		const int singleLineAlign = alignLast >= 0 && (alignLast & 4) ? alignLast & 3 : textAlign;
		const bool hangSpaces = whiteSpace == 0 || whiteSpace == 4;

#ifdef GEA_EMBEDDED_HAS_GENERATED_FONTS
		if (fontId >= 0) {
			const int fontSize = static_cast<int>(scale * kBitmapFontHeight + 0.5f);
			if (gea::framework::graphics::FontRegistry::rasterizedFamily(fontId, fontSize, fontWeight, fontStretch).valid()) {
				if (noWrap)
					drawRasterizedSingleLine(text, x, y, maxWidth, color, singleLineAlign, containerWidth, fontId, fontSize, lineHeight, overflowEllipsis, clipX0, clipY0, clipX1, clipY1, coverageSink, fontWeight, fontStretch);
				else
					drawRasterizedWrapped(text, textBytes, x, y, maxWidth, color, textAlign, containerWidth, fontId, fontSize, lineHeight, clipX0, clipY0, clipX1, clipY1,
					                      overflowEllipsis ? maxHeight : 0, firstLineIndent, alignLast, hangSpaces, lineLimit, ellipsis, coverageSink, fontWeight, fontStretch, command.text.wrapDrop, command.text.lastLineDrop);
				return;
			}
		}
#else
		(void)fontId;
		(void)textBytes;
		(void)maxHeight;
#endif
		if (noWrap)
			drawBitmapSingleLine(text, x, y, maxWidth, color, scale, singleLineAlign, containerWidth, lineHeight, overflowEllipsis, clipX0, clipY0, clipX1, clipY1, coverageSink, fontWeight, fontStretch);
		else
			drawBitmapWrapped(text, x, y, maxWidth, color, scale, textAlign, containerWidth, lineHeight, clipX0, clipY0, clipX1, clipY1, firstLineIndent, alignLast, hangSpaces, lineLimit, ellipsis, coverageSink, fontWeight, fontStretch, command.text.wrapDrop, command.text.lastLineDrop);
	}

#if GEA_CSS_WRITING_MODE
	// Paints a DrawText command whose `vertical` is set; drawWrapped never sees one.
	static void drawVertical(const DisplayCommand &command);
#endif

private:
	// CSS block-ellipsis for the last painted line of a clamped block: the
	// string, whether it is the default one, and the room from the run's x to
	// the end of its line box.
	// Built for every DrawText replay, so fields go in size order and the
	// command's ellipsis style is borrowed rather than copied.
	struct BlockEllipsis {
		const char *text;
		// DrawText::ellipsisStyle of the command being drawn; null draws the
		// ellipsis in the run's style.
		const BlockEllipsisStyle *style;
		bool automatic;
		// The run's white-space, which decides where the ellipsis may cut it.
		int8_t whiteSpace;
		gea::framework::graphics::pixel::native_t emphasisColor;
		int width;
		// Also carries the text-emphasis marks of every painted line.
		int emphasis;
	};

#if GEA_CSS_TEXT_EMPHASIS
	// One text-emphasis mark centred at (cx, cy): rows of spans, painted or
	// added to the coverage sink of a text-clipped background.
	static void fillEmphasisMark(int shape, bool open, int cx, int cy, int r, gea::framework::graphics::pixel::native_t color,
	                             const TextCoverageSink *sink)
	{
		const auto span = [&](int y, int x0, int x1) {
			if (x1 < x0) return;
			if (sink) {
				for (int x = x0; x <= x1; ++x) sink->add(x, y, 255);
				return;
			}
			gea::platform::display::Display::fillRect(x0, y, x1 - x0 + 1, 1, color);
		};
		const int top = cy - r, bottom = shape == 4 ? cy + r / 2 : cy + r;
		for (int y = top; y <= bottom; ++y) {
			const float dy = static_cast<float>(y) + 0.5f - static_cast<float>(cy);
			if (shape == 4) {
				// A triangle pointing up, as wide at its base as it is tall.
				const int half = static_cast<int>(static_cast<float>(y - top + 1) * static_cast<float>(r) / static_cast<float>(bottom - top + 1));
				span(y, cx - half, cx + half - 1);
				continue;
			}
			const float rx = shape == 5 ? static_cast<float>(r) * 0.5f : static_cast<float>(r);
			const float ry = static_cast<float>(r);
			const float inside = 1.0f - (dy * dy) / (ry * ry);
			if (inside < 0.0f) continue;
			const int half = static_cast<int>(std::lround(rx * std::sqrt(inside)));
			const int ring = shape == 3 || open ? std::max(1, r / 3) : 0;
			const float innerR = static_cast<float>(r - ring);
			const float innerInside = innerR > 0.0f ? 1.0f - (dy * dy) / (innerR * innerR) : -1.0f;
			if (ring && innerInside >= 0.0f) {
				const int innerHalf = static_cast<int>(std::lround(innerR * (shape == 5 ? 0.5f : 1.0f) * std::sqrt(innerInside)));
				span(y, cx - half, cx - innerHalf - 1);
				span(y, cx + innerHalf, cx + half - 1);
				// A double circle also has a filled dot inside its ring.
				const float dot = static_cast<float>(r) * 0.45f;
				const float dotInside = shape == 3 ? 1.0f - (dy * dy) / (dot * dot) : -1.0f;
				if (dotInside >= 0.0f) {
					const int dotHalf = static_cast<int>(std::lround(dot * std::sqrt(dotInside)));
					span(y, cx - dotHalf, cx + dotHalf - 1);
				}
			} else {
				span(y, cx - half, cx + half - 1);
			}
		}
	}

	// CSS text-emphasis: one mark per character that is not a space or
	// punctuation, centred on its advance, over or under the glyph box.
	template <class Advance>
	static void drawEmphasisMarks(const char *line, int bytes, int x, int lineBoxY, int glyphHeight, int fontSize,
	                              const BlockEllipsis &extras, const Advance &advanceOf, const TextCoverageSink *sink)
	{
		const int shape = extras.emphasis & 7;
		const bool transparent = (extras.emphasis & 0x60) == 0x40;
		if (!shape || (transparent && !sink)) return;
		const int r = std::max(1, (shape == 2 || shape == 3 ? 17 : 9) * fontSize / 100);
		const int gap = std::max(1, fontSize / 10);
		const int cy = (extras.emphasis & 0x10) ? lineBoxY + glyphHeight + gap + r : lineBoxY - gap - r;
		int penX = x;
		for (const char *p = line, *end = line + bytes; p < end && *p;) {
			const int cp = nextUtf8Codepoint(p);
			const int advance = advanceOf(cp);
			const bool punctuation = cp < 128 && cp > ' ' && std::strchr("!\"#%&'()*,-./:;?@[\\]_{}", cp);
			if (cp > ' ' && cp != 0xA0 && !punctuation)
				fillEmphasisMark(shape, (extras.emphasis & 8) != 0, penX + advance / 2, cy, r, extras.emphasisColor, sink);
			penX += advance;
		}
	}
#endif

	// Keeps the line when the ellipsis (`reserve` px) still fits after it,
	// otherwise cuts it at the last soft wrap opportunity that leaves room
	// (nothing when none does), drops collapsible spaces before the cut, then
	// appends `ellipsis` unless it is null (drawn apart in its own style).
	// Returns the width of what it wrote to `out` (NUL-terminated).
	template <class Advance>
	static int ellipsizedLine(const char *line, int bytes, int budget, const char *ellipsis, int reserve, int whiteSpace,
	                          const Advance &advanceOf, char *out, int capacity)
	{
		const int ellipsisBytes = ellipsis ? static_cast<int>(std::strlen(ellipsis)) : 0;
		// pre and break-spaces keep their spaces; nowrap and pre have no soft
		// wrap opportunities at them.
		const bool keepSpaces = whiteSpace == 2 || whiteSpace == 5;
		const bool spaceBreaks = whiteSpace != 1 && whiteSpace != 2;
		int len = 0, width = 0;
		int keptLen = 0, keptWidth = 0;
		int breakLen = 0, breakWidth = 0;
		bool whole = true;
		for (const char *p = line, *end = line + bytes; p < end;) {
			const char *glyphStart = p;
			const int cp = nextUtf8Codepoint(p);
			const int advance = advanceOf(cp);
			const int glyphBytes = static_cast<int>(p - glyphStart);
			if (len + glyphBytes + ellipsisBytes >= capacity) { whole = false; break; }
			if (cp == ' ' && spaceBreaks && keptWidth + reserve <= budget) { breakLen = keptLen; breakWidth = keptWidth; }
			std::memcpy(out + len, glyphStart, glyphBytes);
			len += glyphBytes;
			width += advance;
			if (cp != ' ' || keepSpaces) { keptLen = len; keptWidth = width; }
		}
		if (!whole || keptWidth + reserve > budget) { keptLen = breakLen; keptWidth = breakWidth; }
		if (ellipsis && keptLen + ellipsisBytes < capacity) {
			std::memcpy(out + keptLen, ellipsis, ellipsisBytes);
			keptLen += ellipsisBytes;
			keptWidth += reserve;
		}
		out[keptLen] = '\0';
		return keptWidth;
	}

	template <class Advance>
	static int advanceWidth(const char *text, const Advance &advanceOf)
	{
		int width = 0;
		for (const char *p = text; *p;) width += advanceOf(nextUtf8Codepoint(p));
		return width;
	}

#ifdef GEA_EMBEDDED_HAS_GENERATED_FONTS
	// Out of line: at most one call per run, and its line buffer and second font
	// stay off the frame of the wrapped-text drawer every DrawText goes through.
	__attribute__((noinline)) static void drawRasterizedEllipsis(const char *line, int bytes, int x, int lineBoxY, int budget, int align,
	                                                             const BlockEllipsis &ellipsis, gea::framework::graphics::pixel::native_t color, int fontId, int fontSize,
	                                                             const gea::framework::graphics::RasterizedFont &font,
	                                                             const TextCoverageSink *coverageSink, int fontWeight = 400, int fontStretch = 1000,
	                                                             int lineBoxOffset = 0)
	{
		const auto advanceOf = [&font](int cp) {
			gea::framework::graphics::Glyph glyph{};
			return font.glyph(cp, &glyph) ? glyph.advance : (font.sizePx() / 2);
		};
		// The ellipsis takes the clamp container's style when it differs from
		// the run's, and then follows the inline boxes the run closes.
		const BlockEllipsisStyle own = ellipsis.style ? *ellipsis.style : BlockEllipsisStyle{};
		gea::framework::graphics::RasterizedFont ownFont = own.fontSize > 0 ? gea::framework::graphics::FontRegistry::rasterizedFamily(own.fontId, own.fontSize) : font;
		const bool apart = own.fontSize > 0 && ownFont.valid();
		const gea::framework::graphics::RasterizedFont &ellipsisFont = apart ? ownFont : font;
		const auto ellipsisAdvance = [&ellipsisFont](int cp) {
			gea::framework::graphics::Glyph glyph{};
			return ellipsisFont.glyph(cp, &glyph) ? glyph.advance : (ellipsisFont.sizePx() / 2);
		};
		// A font without U+2026 substitutes '?'; the default is then "...".
		gea::framework::graphics::Glyph glyph{};
		const bool horizontalEllipsis = ellipsisFont.glyph(0x2026, &glyph) && glyph.codepoint == 0x2026;
		const char *text = ellipsis.automatic && !horizontalEllipsis ? "..." : ellipsis.text;
		const int inset = apart ? own.inset : 0;
		const int ellipsisWidth = advanceWidth(text, ellipsisAdvance);
		char buf[kWrappedLineBufferBytes + 1];
		const int kept = ellipsizedLine(line, bytes, budget, apart ? nullptr : text, inset + ellipsisWidth, ellipsis.whiteSpace, advanceOf,
		                                buf, static_cast<int>(sizeof(buf)));
		const int lineX = x + alignedOffset(align, budget, apart ? kept + inset + ellipsisWidth : kept);
		if (coverageSink) rasterizedGlyphRun(buf, lineX, lineBoxY, fontId, fontSize, *coverageSink, fontWeight, fontStretch);
		else drawStyledTextFontFamily(buf, lineX, lineBoxY, color, fontId, fontSize, fontWeight, fontStretch);
		if (!apart) return;
		// On the run's baseline. An ellipsis that took the whole line sits
		// alone in it, on the root box's line (layout shortened it:
		// ellipsisEmptiedLineDrop), from the line's top.
		const int ex = lineX + kept + inset;
		const int ey = kept == 0 ? lineBoxY - lineBoxOffset : lineBoxY + font.ascender() - ellipsisFont.ascender();
		if (coverageSink) rasterizedGlyphRun(text, ex, ey, own.fontId, own.fontSize, *coverageSink);
		else gea::platform::display::Display::drawTextFontFamily(text, ex, ey, own.color, own.fontId, own.fontSize);
	}

	static void drawRasterizedWrapped(const char *text, int textBytes, int x, int y, int maxWidth, gea::framework::graphics::pixel::native_t color, int textAlign, int containerWidth, int fontId, int fontSize, int lineHeight, int clipX0, int clipY0, int clipX1, int clipY1, int ellipsisMaxHeight = 0, int firstLineIndent = 0, int alignLast = -1, bool hangSpaces = false, int lineLimit = 0, const BlockEllipsis &ellipsis = {}, const TextCoverageSink *coverageSink = nullptr, int fontWeight = 400, int fontStretch = 1000, int wrapDrop = 0, int lastLineDrop = 0)
	{
		// Inline continuation: the run's first line starts `firstLineIndent` px in
		// from the box's left edge (the pen position it inherited from the box
		// before it on that line box) and therefore has that much less room. A
		// negative indent is the leading-whitespace trim — see
		// InlineFlowMeasure::firstLineIndentAdjust.
		const auto lineBudget_ = [&](int li) {
			const int budget = li == 0 ? maxWidth - firstLineIndent : maxWidth;
			return budget < 1 ? 1 : budget;
		};
		const auto lineOriginX_ = [&](int li) { return li == 0 ? x + firstLineIndent : x; };
		// The trimmed leading space still sits in line 0's width; aligning must skip it.
		const auto trimmedIndent_ = [&](int li) { return li == 0 && firstLineIndent < 0 ? -firstLineIndent : 0; };
		gea::framework::graphics::RasterizedFont font = gea::framework::graphics::FontRegistry::rasterizedFamily(fontId, fontSize, fontWeight, fontStretch);
		if (!font.valid()) return;

		const int glyphHeight = font.lineHeight();
		const int lineAdvance = lineHeight > 0 ? lineHeight : glyphHeight;
		const int lineBoxOffset = lineHeight > 0 ? (lineAdvance - glyphHeight) / 2 : 0;
		// The space advance only serves hanging-space alignment, which a
		// start-aligned run without text-align-last never does: skip the glyph
		// lookup on that common path. lineAlignment() returns a non-zero
		// alignment only from textAlign or the alignLast bits.
		const bool alignsHangingSpaces = hangSpaces && (textAlign != 0 || (alignLast >= 0 && (alignLast & 3) != 0));
		gea::framework::graphics::Glyph spaceGlyph{};
		const int spaceAdvance = !alignsHangingSpaces ? 0 : font.glyph(' ', &spaceGlyph) ? spaceGlyph.advance : font.sizePx() / 2;
		// Emphasis marks reach past a line's glyph box, which a row clip must include.
#if GEA_CSS_TEXT_EMPHASIS
		const auto glyphAdvance = [&font](int cp) {
			gea::framework::graphics::Glyph glyph{};
			return font.glyph(cp, &glyph) ? glyph.advance : (font.sizePx() / 2);
		};
		const int markAbove = (ellipsis.emphasis & 7) && !(ellipsis.emphasis & 0x10) ? fontSize : 0;
		const int markBelow = (ellipsis.emphasis & 7) && (ellipsis.emphasis & 0x10) ? fontSize : 0;
#else
		const int markAbove = 0, markBelow = 0;
#endif
		// Multi-line clamp (text-overflow: ellipsis on WRAPPED text): the content
		// box caps how many lines draw; the last budgeted line renders through
		// the single-line ellipsis routine when more text would follow it.
		const int lineBudget = ellipsisMaxHeight > 0 ? (ellipsisMaxHeight / lineAdvance > 0 ? ellipsisMaxHeight / lineAdvance : 1) : 0x7fffffff;

		// Cache lookup: if the same (text content, layout params) was laid out
		// previously, skip the per-glyph advance loop and iterate the cached
		// chars[] array directly. See LineBreakCacheEntry comment.
		LineBreakCacheEntry *cached = cachedLineBreaks(text, textBytes, maxWidth, firstLineIndent, fontId, fontSize, lineAdvance,
		                                               fontWeight, fontStretch, font);

		// Iterate cached (or freshly populated) lines with the Y-clip filter.
		// Above-clip lines skip the entire render call. The lineStart pointer
		// advances via cached `chars` — no per-glyph advance work.
		if (cached) {
			const LineBreakCacheEntry &entry = *cached;
			int penY = y;
			const char *lineStart = text;
			const int lastLine = (lineLimit > 0 && lineLimit < entry.lineCount ? lineLimit : entry.lineCount) - 1;
			for (int li = 0; li < entry.lineCount; li++) {
				if (li == 1) penY += wrapDrop;
				if (li > 0 && li == entry.lineCount - 1) penY += lastLineDrop;
				if (penY + lineBoxOffset - markAbove > clipY1 || (lineLimit > 0 && li >= lineLimit)) break;
				if (ellipsis.text && li == lastLine) {
					if (penY + lineBoxOffset + glyphHeight - 1 >= clipY0)
						drawRasterizedEllipsis(lineStart, entry.renderBytes[li], lineOriginX_(li), penY + lineBoxOffset,
						                       ellipsis.width - (li == 0 ? firstLineIndent : 0), textAlign, ellipsis,
						                       color, fontId, fontSize, font, coverageSink, fontWeight, fontStretch, lineBoxOffset);
					return;
				}
				if (li == lineBudget - 1 && li < entry.lineCount - 1) {
					// Last budgeted line with more text behind it: ellipsize the rest.
						drawRasterizedSingleLine(lineStart, lineOriginX_(li), penY, lineBudget_(li), color, textAlign, containerWidth,
						                         fontId, fontSize, lineHeight, /*ellipsis=*/true,
						                         clipX0, clipY0, clipX1, clipY1, coverageSink, fontWeight, fontStretch);
					return;
				}
				const int chars = entry.renderBytes[li];
				const int lineBoxY = penY + lineBoxOffset;
				if (lineBoxY + glyphHeight - 1 + markBelow >= clipY0) {
					const int lineWidth = entry.lineWidths[li];
					const int align = lineAlignment(textAlign, alignLast, lineStart, entry.consumedBytes[li], li == entry.lineCount - 1);
					const int hanging = hangSpaces && align ? hangingSpaceWidth(lineStart, chars, spaceAdvance) : 0;
					const int alignWidth = align == 2 ? endAlignedWidth(font, lineStart, chars, lineWidth) : lineWidth;
					const int lineX = lineOriginX_(li) + alignedOffset(align, containerWidth, alignWidth - hanging - trimmedIndent_(li));
					if (lineX <= clipX1 && lineX + lineWidth - 1 >= clipX0) {
						char lineBuffer[kWrappedLineBufferBytes + 1];
						const int copyLen = chars < kWrappedLineBufferBytes ? chars : kWrappedLineBufferBytes;
						std::memcpy(lineBuffer, lineStart, copyLen);
						lineBuffer[copyLen] = '\0';
						if (coverageSink) rasterizedGlyphRun(lineBuffer, lineX, lineBoxY, fontId, fontSize, *coverageSink, fontWeight, fontStretch);
						else drawStyledTextFontFamily(lineBuffer, lineX, lineBoxY, color, fontId, fontSize, fontWeight, fontStretch);
					}
#if GEA_CSS_TEXT_EMPHASIS
					drawEmphasisMarks(lineStart, chars, lineX, lineBoxY, glyphHeight, fontSize, ellipsis, glyphAdvance, coverageSink);
#endif
				}
				lineStart += entry.consumedBytes[li];
				penY += lineAdvance;
			}
			return;
		}

		// Fallback for the cache-overflow case (text with > 64 lines).
		const char *lineStart = text;
		int penY = y;
		int li = 0;
		while (*lineStart) {
			if (penY + lineBoxOffset - markAbove > clipY1 || (lineLimit > 0 && li >= lineLimit)) break;
			if (li == lineBudget - 1) {
				// Budget reached: ellipsize whatever remains onto this final line.
				drawRasterizedSingleLine(lineStart, lineOriginX_(li), penY, lineBudget_(li), color, textAlign, containerWidth,
				                         fontId, fontSize, lineHeight, /*ellipsis=*/true,
				                         clipX0, clipY0, clipX1, clipY1, coverageSink, fontWeight, fontStretch);
				return;
			}
			const int lineIndex = li;
			li++;

			const WrappedLine line = nextWrappedLine(lineStart, lineBudget_(lineIndex),
													 [&](int cp, int nextCp) { return font.advance(cp, nextCp); });
			if (lineIndex == 1) penY += wrapDrop;
			if (lineIndex > 0 && !lineStart[line.consumedBytes]) penY += lastLineDrop;

			const int lineBoxY = penY + lineBoxOffset;
			if (ellipsis.text && (li == lineLimit || !lineStart[line.consumedBytes])) {
				if (lineBoxY + glyphHeight - 1 >= clipY0)
					drawRasterizedEllipsis(lineStart, line.renderBytes, lineOriginX_(lineIndex), lineBoxY,
					                       ellipsis.width - (lineIndex == 0 ? firstLineIndent : 0), textAlign, ellipsis,
					                       color, fontId, fontSize, font, coverageSink, fontWeight, fontStretch, lineBoxOffset);
				return;
			}
			if (lineBoxY + glyphHeight - 1 + markBelow >= clipY0) {
				const int align = lineAlignment(textAlign, alignLast, lineStart, line.consumedBytes, !lineStart[line.consumedBytes]);
				const int hanging = hangSpaces && align ? hangingSpaceWidth(lineStart, line.renderBytes, spaceAdvance) : 0;
				const int alignWidth = align == 2 ? endAlignedWidth(font, lineStart, line.renderBytes, line.width) : line.width;
				const int lineX = lineOriginX_(lineIndex) + alignedOffset(align, containerWidth, alignWidth - hanging - trimmedIndent_(lineIndex));
				if (lineX <= clipX1 && lineX + line.width - 1 >= clipX0) {
					char lineBuffer[kWrappedLineBufferBytes + 1];
					const int copyLen = line.renderBytes < kWrappedLineBufferBytes ? line.renderBytes : kWrappedLineBufferBytes;
					std::memcpy(lineBuffer, lineStart, copyLen);
					lineBuffer[copyLen] = '\0';
				if (coverageSink) rasterizedGlyphRun(lineBuffer, lineX, lineBoxY, fontId, fontSize, *coverageSink, fontWeight, fontStretch);
				else drawStyledTextFontFamily(lineBuffer, lineX, lineBoxY, color, fontId, fontSize, fontWeight, fontStretch);
				}
#if GEA_CSS_TEXT_EMPHASIS
				drawEmphasisMarks(lineStart, line.renderBytes, lineX, lineBoxY, glyphHeight, fontSize, ellipsis, glyphAdvance, coverageSink);
#endif
			}

			lineStart += line.consumedBytes;
			penY += lineAdvance;
		}
	}

	// white-space: nowrap path. Lays the run out as a single line (newlines end
	// the line) and, when it overflows maxWidth, truncates at a glyph boundary —
	// appending an ASCII "..." when text-overflow: ellipsis is set, or hard-
	// clipping at the box edge otherwise. The truncated run always fits within
	// maxWidth, so it never wraps and never spills past the content box.
	static void drawRasterizedSingleLine(const char *text, int x, int y, int maxWidth, gea::framework::graphics::pixel::native_t color, int textAlign, int containerWidth, int fontId, int fontSize, int lineHeight, bool ellipsis, int clipX0, int clipY0, int clipX1, int clipY1, const TextCoverageSink *coverageSink = nullptr, int fontWeight = 400, int fontStretch = 1000)
	{
		gea::framework::graphics::RasterizedFont font = gea::framework::graphics::FontRegistry::rasterizedFamily(fontId, fontSize, fontWeight, fontStretch);
		if (!font.valid()) return;

		const int glyphHeight = font.lineHeight();
		const int lineAdvance = lineHeight > 0 ? lineHeight : glyphHeight;
		const int lineBoxOffset = lineHeight > 0 ? (lineAdvance - glyphHeight) / 2 : 0;
		const int lineBoxY = y + lineBoxOffset;
		if (lineBoxY > clipY1 || lineBoxY + glyphHeight - 1 < clipY0) return;
		if (maxWidth <= 0) maxWidth = 32767;

		const auto advanceOf = [&font](int cp, int nextCp = 0) { return font.advance(cp, nextCp); };

		// Full single-line advance width (stop at the first newline).
		int fullWidth = 0;
		for (const char *p = text; *p && *p != '\n';)
		{
			const int cp = nextUtf8Codepoint(p);
			fullWidth += advanceOf(cp, followingTextCodepoint(p));
		}

		char buf[256];
		int len = 0;
		int drawnWidth = 0;
		constexpr int kBufCap = static_cast<int>(sizeof(buf));

		if (fullWidth <= maxWidth) {
			for (const char *p = text; *p && *p != '\n' && len < kBufCap - 1; ++p) buf[len++] = *p;
			drawnWidth = fullWidth;
		}
		else if (ellipsis)
		{
			const int ellipsisWidth = advanceOf('.', '.') * 2 + advanceOf('.');
			int w = 0;
			int previousCp = 0;
			const char *p = text;
			while (*p && *p != '\n')
			{
				const char *glyphStart = p;
				const int cp = nextUtf8Codepoint(p);
				const int candidateWidth =
					w + advanceOf(cp) + (previousCp ? advanceOf(previousCp, cp) - advanceOf(previousCp) : 0);
				const int withEllipsis = candidateWidth - advanceOf(cp) + advanceOf(cp, '.') + ellipsisWidth;
				if (withEllipsis > maxWidth) break;
				const int bytes = static_cast<int>(p - glyphStart);
				if (len + bytes > kBufCap - 4) break; // leave room for "..." + NUL
				for (int i = 0; i < bytes; ++i)
					buf[len++] = glyphStart[i];
				w = candidateWidth;
				previousCp = cp;
			}
			buf[len++] = '.';
			buf[len++] = '.';
			buf[len++] = '.';
			drawnWidth = w + ellipsisWidth + (previousCp ? advanceOf(previousCp, '.') - advanceOf(previousCp) : 0);
		}
		else
		{
			int w = 0;
			int previousCp = 0;
			const char *p = text;
			while (*p && *p != '\n')
			{
				const char *glyphStart = p;
				const int cp = nextUtf8Codepoint(p);
				const int candidateWidth =
					w + advanceOf(cp) + (previousCp ? advanceOf(previousCp, cp) - advanceOf(previousCp) : 0);
				if (candidateWidth > maxWidth && len > 0) break;
				const int bytes = static_cast<int>(p - glyphStart);
				if (len + bytes > kBufCap - 1) break;
				for (int i = 0; i < bytes; ++i)
					buf[len++] = glyphStart[i];
				w = candidateWidth;
				previousCp = cp;
			}
			drawnWidth = w;
		}

		if (len <= 0) return;
		buf[len] = '\0';
		const int xOffset = alignedOffset(textAlign, containerWidth, drawnWidth);
		if (coverageSink) rasterizedGlyphRun(buf, x + xOffset, lineBoxY, fontId, fontSize, *coverageSink, fontWeight, fontStretch);
		else drawStyledTextFontFamily(buf, x + xOffset, lineBoxY, color, fontId, fontSize, fontWeight, fontStretch);
	}
#endif

	// Out of line like drawRasterizedEllipsis: inlined, its line buffer was
	// half the frame of the wrapped-text drawer.
	__attribute__((noinline)) static void drawBitmapEllipsis(const char *line, int bytes, int x, int y, int budget, int align,
	                                                         const BlockEllipsis &ellipsis, gea::framework::graphics::pixel::native_t color, float scale, int glyphWidth,
	                                                         const TextCoverageSink *coverageSink)
	{
		char buf[kWrappedLineBufferBytes + 1];
		// The bitmap font has no U+2026.
		const char *text = ellipsis.automatic ? "..." : ellipsis.text;
		const auto advanceOf = [glyphWidth](int) { return glyphWidth; };
		const int width = ellipsizedLine(line, bytes, budget, text, advanceWidth(text, advanceOf), ellipsis.whiteSpace, advanceOf,
		                                 buf, static_cast<int>(sizeof(buf)));
		int penX = x + alignedOffset(align, budget, width);
		for (const char *glyph = buf; *glyph;) {
			const char *glyphStart = glyph;
			nextUtf8Codepoint(glyph);
			char one[5] = {};
			std::memcpy(one, glyphStart, static_cast<std::size_t>(glyph - glyphStart));
			if (coverageSink) bitmapGlyphRun(one, penX, y, scale, *coverageSink);
			else gea::platform::display::Display::drawText(one, penX, y, color, scale);
			penX += glyphWidth;
		}
	}

	static void drawBitmapWrapped(const char *text, int x, int y, int maxWidth, gea::framework::graphics::pixel::native_t color, float scale, int textAlign, int containerWidth, int lineHeight, int clipX0, int clipY0, int clipX1, int clipY1, int firstLineIndent = 0, int alignLast = -1, bool hangSpaces = false, int lineLimit = 0, const BlockEllipsis &ellipsis = {}, const TextCoverageSink *coverageSink = nullptr, int fontWeight = 400, int fontStretch = 1000, int wrapDrop = 0, int lastLineDrop = 0)
	{
		if (scale < 0.1f) scale = 1.0f;
		int glyphWidth = static_cast<int>(kBitmapFontWidth * scale + 0.5f);
		int glyphHeight = static_cast<int>(kBitmapFontHeight * scale + 0.5f);
		if (glyphWidth < 1) glyphWidth = 1;
		if (glyphHeight < 1) glyphHeight = 1;
		const int lineAdvance = lineHeight > 0 ? lineHeight : glyphHeight;

		const char *lineStart = text;
		int penY = y;
		int lineIndex = 0;

		while (*lineStart) {
			if (penY > clipY1 || (lineLimit > 0 && lineIndex >= lineLimit)) break;
			// See drawRasterizedWrapped: line 0 of an inline continuation starts at
			// the inherited pen and has that much less room.
			const int budget = lineIndex == 0 ? maxWidth - firstLineIndent : maxWidth;
			const int lineOriginX = lineIndex == 0 ? x + firstLineIndent : x;
			const int trimmedIndent = lineIndex == 0 && firstLineIndent < 0 ? -firstLineIndent : 0;
			const WrappedLine line =
				nextWrappedLine(lineStart, budget < 1 ? 1 : budget, [&](int, int) { return glyphWidth; });
			if (lineIndex == 1) penY += wrapDrop;
			if (lineIndex > 0 && !lineStart[line.consumedBytes]) penY += lastLineDrop;
			lineIndex++;
			if (ellipsis.text && (lineIndex == lineLimit || !lineStart[line.consumedBytes])) {
				if (penY + glyphHeight - 1 >= clipY0)
					drawBitmapEllipsis(lineStart, line.renderBytes, lineOriginX, penY, ellipsis.width - (lineIndex == 1 ? firstLineIndent : 0),
					                   textAlign, ellipsis, color, scale, glyphWidth, coverageSink);
				return;
			}

			if (penY + glyphHeight - 1 >= clipY0) {
				const int align = lineAlignment(textAlign, alignLast, lineStart, line.consumedBytes, !lineStart[line.consumedBytes]);
				const int hanging = hangSpaces && align ? hangingSpaceWidth(lineStart, line.renderBytes, glyphWidth) : 0;
				const int lineX = lineOriginX + alignedOffset(align, containerWidth, line.width - hanging - trimmedIndent);
				int penX = lineX;
				if (penX <= clipX1 && penX + line.width - 1 >= clipX0) {
					const char *glyph = lineStart;
					const char *renderEnd = lineStart + line.renderBytes;
					while (glyph < renderEnd) {
						const char *glyphStart = glyph;
						nextUtf8Codepoint(glyph);
						char buf[5] = {};
						const int bytes = static_cast<int>(glyph - glyphStart);
						std::memcpy(buf, glyphStart, bytes);
						if (coverageSink) bitmapGlyphRun(buf, penX, penY, scale, *coverageSink);
						else gea::platform::display::Display::drawText(buf, penX, penY, color, scale);
						penX += glyphWidth;
					}
				}
#if GEA_CSS_TEXT_EMPHASIS
				drawEmphasisMarks(lineStart, line.renderBytes, lineX, penY, glyphHeight, glyphHeight, ellipsis, [glyphWidth](int) { return glyphWidth; }, coverageSink);
#endif
			}

			lineStart += line.consumedBytes;
			penY += lineAdvance;
		}
	}

	// Bitmap-font nowrap path — fixed-cell analogue of drawRasterizedSingleLine.
	// Like drawBitmapWrapped, it treats each CODEPOINT as one fixed-width cell:
	// that is what `measureBitmap` charges for, so counting bytes here put the
	// truncation, the ellipsis budget and the alignment offset in different units
	// from the layout that placed the text.
	static void drawBitmapSingleLine(const char *text, int x, int y, int maxWidth, gea::framework::graphics::pixel::native_t color, float scale, int textAlign, int containerWidth, int lineHeight, bool ellipsis, int clipX0, int clipY0, int clipX1, int clipY1, const TextCoverageSink *coverageSink = nullptr, int fontWeight = 400, int fontStretch = 1000)
	{
		(void)lineHeight;
		if (scale < 0.1f) scale = 1.0f;
		int glyphWidth = static_cast<int>(kBitmapFontWidth * scale + 0.5f);
		int glyphHeight = static_cast<int>(kBitmapFontHeight * scale + 0.5f);
		if (glyphWidth < 1) glyphWidth = 1;
		if (glyphHeight < 1) glyphHeight = 1;
		const int penY = y;
		if (penY > clipY1 || penY + glyphHeight - 1 < clipY0) return;
		if (maxWidth <= 0) maxWidth = 32767;

		int fullChars = 0;
		for (const char *p = text; *p && *p != '\n';) {
			nextUtf8Codepoint(p);
			fullChars++;
		}
		const int fullWidth = fullChars * glyphWidth;

		int drawChars = fullChars;
		bool addEllipsis = false;
		if (fullWidth > maxWidth) {
			if (ellipsis) {
				const int ellipsisWidth = 3 * glyphWidth;
				const int budget = maxWidth > ellipsisWidth ? maxWidth - ellipsisWidth : 0;
				drawChars = budget / glyphWidth;
				addEllipsis = true;
			} else {
				drawChars = maxWidth / glyphWidth;
				if (drawChars < 1) drawChars = 1;
			}
			if (drawChars > fullChars) drawChars = fullChars;
		}

		const int drawnWidth = drawChars * glyphWidth + (addEllipsis ? 3 * glyphWidth : 0);
		if (drawnWidth <= 0) return;
		int penX = x + alignedOffset(textAlign, containerWidth, drawnWidth);
		if (penX > clipX1 || penX + drawnWidth - 1 < clipX0) return;
		const char *glyph = text;
		for (int i = 0; i < drawChars && *glyph && *glyph != '\n'; ++i) {
			const char *glyphStart = glyph;
			nextUtf8Codepoint(glyph);
			char b[5] = {};
			std::memcpy(b, glyphStart, static_cast<std::size_t>(glyph - glyphStart));
			if (coverageSink) bitmapGlyphRun(b, penX, penY, scale, *coverageSink);
			else gea::platform::display::Display::drawText(b, penX, penY, color, scale);
			penX += glyphWidth;
		}
		if (addEllipsis) {
			for (int i = 0; i < 3; ++i) {
				char b[2] = { '.', '\0' };
				if (coverageSink) bitmapGlyphRun(b, penX, penY, scale, *coverageSink);
				else gea::platform::display::Display::drawText(b, penX, penY, color, scale);
				penX += glyphWidth;
			}
		}
	}

	static int alignedOffset(int textAlign, int containerWidth, int lineWidth)
	{
		int offset = 0;
		if (textAlign == 1) offset = (containerWidth - lineWidth) / 2;
		else if (textAlign == 2) offset = containerWidth - lineWidth;
		return offset < 0 ? 0 : offset;
	}

	// text-align-last aligns every line a forced break ends and, when the run
	// closes its paragraph, the run's final line (see DrawText::alignLast).
	static int lineAlignment(int textAlign, int alignLast, const char *lineStart, int consumedBytes, bool finalLine)
	{
		if (alignLast < 0) return textAlign;
		const bool forcedBreak = consumedBytes > 0 && lineStart[consumedBytes - 1] == '\n';
		return forcedBreak || (finalLine && (alignLast & 4)) ? alignLast & 3 : textAlign;
	}

	// Collapsible spaces that end a line hang, so alignment must not count them.
	static int hangingSpaceWidth(const char *line, int bytes, int spaceAdvance)
	{
		int width = 0;
		for (; bytes > 0 && line[bytes - 1] == ' '; --bytes) width += spaceAdvance;
		return width;
	}

#if GEA_CSS_WRITING_MODE
	template <class Advance, class Paint>
	static void drawVerticalLines(const DisplayCommand &command, const char *text, int glyphHeight, int spaceAdvance, Advance advance, Paint paint);
#endif
};

}  // namespace

void Tree::setText(int node, const char *text)
{
	auto &perf = refreshPerfStatsMutable();
	ScopedRefreshStat timer(perf.treeSetTextUs);
	GEA_REFRESH_PERF(perf.treeSetTextCalls++);
	if (node < 0 || node >= nodeCount() || !text) return;
	Node &target = this->node(node);
	if (target.text == text) return;
	GEA_REFRESH_PERF(perf.treeSetTextChanged++);
	// Hidden subtree: just store the text. A display:none node paints nothing, so
	// dirtying it for a text change would churn layout (its zero-size box defeats
	// the bbox prediction below -> full relayout) and drop the static-backdrop
	// cache every tick — a hidden ticking label re-baked the rotary's 230k-px
	// floor gradient (~185ms) on every value change. The display-toggle path
	// re-records the subtree with the fresh text when it becomes visible.
	{
		int guard = 0;
		for (int a = node; a >= 0 && a < nodeCount() && guard <= nodeCount(); a = this->node(a).parent, ++guard)
		{
			// A `<window>` is `display: none` only to the tree around it; its
			// subtree shows in its own window. Stopping here keeps a label in a
			// window from being stored as hidden: its box was never re-measured,
			// so a growing label stayed clipped to its first width.
			if (gea::embedded::ui::isDetachedRoot(this->node(a))) break;
			if (this->node(a).computedStyle().display == 1)
			{
				// Same realloc-dangle guard as the visible path below: a node hidden
				// NOW may still have retained commands from when it was visible.
				const char *gid_oldBuffer = target.text.c_str();
				target.text.assign(text);
				if (target.text.c_str() != gid_oldBuffer) DisplayList::instance().scrubNodeText(gid_oldBuffer);
				GEA_REFRESH_PERF(perf.treeSetTextHidden++);
				return;
			}
		}
	}
	// Dynamic-leaf text (a ticking fps badge, a clock): mark it STICKY-excluded so
	// every future backdrop bake skips it, and only drop the existing cache when
	// this node's pixels are actually baked into it. An excluded ticker updates
	// through the normal dirty-region replay without ever touching the backdrop.
	// Sticky on purpose: a decaying cooldown re-baked the ticker in whenever its
	// text went stable for a few seconds, and the next change invalidated again —
	// each cycle a full-screen rebake+sync that flashed the static stage at
	// fps-jitter-random times. The INITIAL set (empty -> value, the mount) is not
	// a tick — marking it would keep every static label out of the first bake.
	{
		auto &st = treeState();
		if (!target.text.empty())
			st.nodeBackdropCooldown[node] = 1;
#ifndef ESP_PLATFORM
		{
			static const bool debugBackdrop = std::getenv("GEA_DEBUG_BACKDROP") != nullptr;
			if (debugBackdrop)
				std::printf("[settext] node=%d '%s'->'%s' backdropActive=%d inBackdrop=%d\n",
										node, target.text.c_str(), text,
										DisplayList::instance().staticBackdropActive() ? 1 : 0,
										st.nodeInBackdrop[node] ? 1 : 0);
		}
#endif
		if (!DisplayList::instance().staticBackdropActive() || st.nodeInBackdrop[node])
			DisplayList::instance().invalidateStaticBackdrop();
	}
	// Glyph-incremental dirty: diff the old text (target.text, not yet overwritten)
	// against the new text to find the unchanged common prefix/suffix, and remember
	// the old box height. If the box stays the same height below, only the middle run
	// differs, so the collector can flush just that run (a ticking counter re-copies
	// only its changed digits instead of the whole — possibly huge — glyph box).
	const std::string gid_new(text);
	const int gid_oldLen = static_cast<int>(target.text.size());
	const int gid_newLen = static_cast<int>(gid_new.size());
	int gid_prefix = 0;
	while (gid_prefix < gid_oldLen && gid_prefix < gid_newLen && target.text[gid_prefix] == gid_new[gid_prefix])
		gid_prefix++;
	int gid_suffix = 0;
	while (gid_suffix < gid_oldLen - gid_prefix && gid_suffix < gid_newLen - gid_prefix &&
	       target.text[gid_oldLen - 1 - gid_suffix] == gid_new[gid_newLen - 1 - gid_suffix])
		gid_suffix++;
	const bool gid_singleLine =
		target.text.find('\n') == std::string::npos && gid_new.find('\n') == std::string::npos;
	const int gid_oldH = target.layout.height;
	// Glyph-run widths must be measured independently of the CSS layout box.
	// measureTextLayoutForNode() intentionally replaces its natural result with an
	// explicit style width. Using it for substring bounds made every substring of a
	// fixed-width label appear equally wide. A shrinking update such as
	// "San Francisco" -> "Lisbon" then dirtied only the new, shorter run (or even a
	// sliver at the box edge), leaving the old trailing glyphs on the physical panel.
	const bool gid_hadPartial = target.render.text_partial_dirty;
	const int gid_previousX0 = gid_hadPartial ? target.render.text_dirty.x0 : 0;
	const int gid_previousX1 = gid_hadPartial ? target.render.text_dirty.x1 : 0;
	const bool gid_canPartial = (!target.render.dirty || gid_hadPartial) &&
			!target.render.bg_recolor_pending && gid_singleLine && target.computedStyle().white_space == 1 &&
			LayoutEngine::physicalTextAlign(target) == 0 && gid_prefix < gid_newLen;
	// Text and recolor shortcuts share their payload. Other pending paint
	// changes require a full node repaint, while consecutive text runs union
	// their extents so none of the earlier changes is forgotten.
	target.render.bg_recolor_pending = 0;
	target.render.text_partial_dirty = 0;
	int gid_preW = 0;
	int gid_rightW = 0;
	if (gid_canPartial) {
		// Pieces of either text may collapse when either one does.
		const bool gid_collapsible = target.text.collapsible() || hasCollapsibleWhitespace(text);
		const std::string gid_pre = gid_new.substr(0, static_cast<size_t>(gid_prefix));
		const std::string gid_oldHead = target.text.substr(0, static_cast<size_t>(gid_oldLen - gid_suffix));
		const std::string gid_newHead = gid_new.substr(0, static_cast<size_t>(gid_newLen - gid_suffix));
		gid_preW = measureSingleLineTextWidthForNode(target, gid_pre.c_str(), gid_collapsible);
		const int gid_oldHeadW = measureSingleLineTextWidthForNode(target, gid_oldHead.c_str(), gid_collapsible);
		const int gid_newHeadW = measureSingleLineTextWidthForNode(target, gid_newHead.c_str(), gid_collapsible);
		if (gid_oldHeadW == gid_newHeadW) {
			// The unchanged suffix stays at the same x position, so it does not need
			// repainting; stop at the end of the changed head.
			gid_rightW = gid_newHeadW;
		} else {
			// The suffix moved, or the new run is shorter. Cover both complete run
			// extents so all shifted/removed glyph pixels are restored from backdrop.
			const int gid_oldTextW = measureSingleLineTextWidthForNode(target, target.text.c_str(), gid_collapsible);
			const int gid_newTextW = measureSingleLineTextWidthForNode(target, gid_new.c_str(), gid_collapsible);
			gid_rightW = gid_oldTextW > gid_newTextW ? gid_oldTextW : gid_newTextW;
		}
	}

	const bool gid_hadLayoutDirty = target.render.layout_dirty != 0;
	target.render.dirty = 1;
	target.render.layout_dirty = 1;
#if GEA_CSS_SCROLLING
	target.render.non_scroll_dirty = 1;
#endif
	target.render.text_layout_stable = 0;
	markNodeDisplayCommandsDirty(node);
	// assign() past capacity reallocates and frees the old buffer, leaving any
	// retained display command's raw text pointer dangling until the re-record.
	// Scrub only when the buffer actually moved — in-place reuse (the common
	// same-or-smaller-length tick) keeps retained commands valid and visible.
	const char *oldBuffer = target.text.c_str();
	target.text.assign(text);
	if (target.text.c_str() != oldBuffer) DisplayList::instance().scrubNodeText(oldBuffer);

	// Predict the new text bbox so AbsoluteLeafRefresh::mode() can skip the
	// full LayoutEngine::layoutNode pass for content-only text frames.
	// Absolute-positioned text can safely accept a bbox change because it is
	// out of flow. In-flow text stays on the fast path only when its measured
	// layout box is unchanged, so flex/grid siblings and parents cannot move.
	//
	// This mirrors TextRenderer::layout's formula exactly, except for the
	// avail_w sourcing: layout receives avail_w from the parent. We don't have
	// it here. For absolute natural-width text we use a deliberately large
	// bound, matching the previous FPS-counter behavior. For in-flow text we
	// require an explicit style width, including percentages already resolved
	// by the stylesheet, so wrapping is measured against the same fixed box.
	// A vertical run (RenderState::vertical_flow) measures across its columns.
	if (target.layout.width > 0 && target.layout.height > 0 &&
	    target.parent >= 0 && target.first_child < 0 &&
	    !hasTransformState(target) && !target.render.vertical_flow) {
		const bool absolute = target.computedStyle().position == 1;
		const bool fixedWidth = target.computedStyle().width != kUnset || target.computedStyle().width_percent != kUnset;
		if (absolute || fixedWidth) {
			const int fixedBoxWidth = target.computedStyle().width != kUnset ? target.computedStyle().width : target.layout.width;
			const int content_w = fixedWidth
				? fixedBoxWidth - target.computedStyle().padding[1] - target.computedStyle().padding[3]
				: 0x4000;  // 16384 px — well beyond any panel dimension
			const TextLayoutMeasure measured = measureTextLayoutForNode(target, content_w);
			if (absolute) {
				target.layout.width = measured.width;
				target.layout.height = measured.height;
				target.render.text_layout_stable = 1;
			} else if (measured.width == target.layout.width && measured.height == target.layout.height) {
				target.render.text_layout_stable = 1;
			}
			// Glyph-incremental: single line + left-aligned + a real change after the
			// common prefix → flush only the changed glyph run. The left edge is the
			// unchanged prefix's width (pixel-identical, never repainted). The right edge:
			// if the total width is unchanged the trailing run is pixel-stable too, so stop
			// at fullWidth-suffixWidth (tightest); if the width changed (proportional digits
			// shift the tail), cover both the old and new extents so no stale pixels remain.
			const bool gid_sameHeight = (measured.height == gid_oldH);
			if (gid_sameHeight && gid_canPartial) {
				const int gid_originX = target.layout.x + target.computedStyle().padding[3];
				constexpr int kTextDirtyPadPx = 4;  // AA / glyph-overhang guard
				const int x0 = gid_originX + gid_preW - kTextDirtyPadPx;
				const int x1 = gid_originX + gid_rightW + kTextDirtyPadPx;
				target.render.text_dirty.x0 = static_cast<int16_t>(gid_hadPartial ? std::min(gid_previousX0, x0) : x0);
				target.render.text_dirty.x1 = static_cast<int16_t>(gid_hadPartial ? std::max(gid_previousX1, x1) : x1);
				target.render.text_partial_dirty = 1;
			}
		}
	}
	if (target.render.text_layout_stable) {
		GEA_REFRESH_PERF(perf.treeSetTextStable++);
		// The pre-measure confirmed the box is unchanged: geometry can't move,
		// so this is paint-only dirt (unless something else already made the
		// node layout-dirty this frame).
		if (!gid_hadLayoutDirty)
			target.render.layout_dirty = 0;
	}
}

bool TextRenderer::canFragmentInlineRuns(const Node &node)
{
	// A host that measures whole strings (CoreText on the Apple targets) does its
	// own line breaking; this engine has no way to ask it where line two starts,
	// so those targets keep flowing each run as one box. The probe is cached: a
	// target either links the hooks or links the weak no-ops.
	static int cached = -1;
	if (cached >= 0) return cached != 0;
	int w = 0;
	int h = 0;
	const int fontId = node.computedStyle().font_id;
	const int fontSize = node.computedStyle().font_size > 0 ? node.computedStyle().font_size : kBitmapFontHeight;
	const bool hostMeasures =
	    gea_host_measure_text_with_variations("Mg",32767,fontId,fontSize,node.computedStyle().font_weight,node.computedStyle().font_stretch,node.computedStyle().line_height,&w,&h) ||
	    gea_host_measure_text_with_style("Mg", 32767, fontId, fontSize, node.computedStyle().font_weight, node.computedStyle().line_height, &w, &h) ||
	    gea_host_measure_text_with_line_height("Mg", 32767, fontId, fontSize, node.computedStyle().line_height, &w, &h) ||
	    gea_host_measure_text("Mg", 32767, fontId, fontSize, &w, &h);
	cached = hostMeasures ? 0 : 1;
	return cached != 0;
}

TextRenderer::InlineFontMetrics TextRenderer::inlineFontMetrics(const ComputedStyle &style)
{
	const int fontSize = style.font_size > 0 ? style.font_size : 16;
	const auto font = gea::framework::graphics::FontRegistry::rasterizedFamily(style.font_id, fontSize);
	InlineFontMetrics metrics{fontSize * 4 / 5, fontSize - fontSize * 4 / 5, fontSize / 2, fontSize, 0, 0};
	int glyphHeight = fontSize;
	if (font.valid()) {
		glyphHeight = font.lineHeight();
		metrics.ascent = font.ascender();
		metrics.descent = glyphHeight - metrics.ascent;
		gea::framework::graphics::Glyph x{};
		if (font.glyph('x', &x) && x.bearingY > 0) metrics.xHeight = x.bearingY;
	}
	const int lineAdvance = style.line_height > 0 ? style.line_height : glyphHeight;
	metrics.strutAscent = (lineAdvance - glyphHeight) / 2 + metrics.ascent;
	metrics.strutDescent = lineAdvance - metrics.strutAscent;
	return metrics;
}

int TextRenderer::baselineOffset(const Node &node, bool last)
{
	const int fontSize = node.computedStyle().font_size > 0 ? node.computedStyle().font_size : 16;
	const auto font = gea::framework::graphics::FontRegistry::rasterizedFamily(node.computedStyle().font_id, fontSize, node.computedStyle().font_weight, node.computedStyle().font_stretch);
	if (!font.valid()) return node.layout.height + node.computedStyle().margin[2];
	const int lineAdvance = node.computedStyle().line_height > 0 ? node.computedStyle().line_height : font.lineHeight();
	const int halfLeading = node.computedStyle().line_height > 0 ? (lineAdvance - font.lineHeight()) / 2 : 0;
	int offset = boxInset(node.computedStyle(), 0) + halfLeading + font.ascender();
	// A line clamp keeps the first line_clamp_lines lines: the last baseline is
	// the last kept line's.
	if (last && node.layout.line_clamp_lines > 0) return offset + (node.layout.line_clamp_lines - 1) * lineAdvance;
	if (last) {
		std::string storage;
		const char *text = textForNode(node, storage);
		const int width = node.computedStyle().white_space == 1 || node.computedStyle().white_space == 2
		    ? 32767 : std::max(1, node.layout.width - boxInsets(node.computedStyle(), true));
		const auto measured = TextMetrics::measure(text, width, node.computedStyle().font_id, fontSize, node.computedStyle().line_height, node.computedStyle().font_weight, node.computedStyle().font_stretch, node.computedStyle().letter_spacing);
		offset += std::max(0, measured.height - lineAdvance);
		if (measured.height > lineAdvance)
			if (const NodeRareData *rare = rareDataFor(static_cast<int>(&node - Tree::instance().nodes()))) offset += rare->wrapDrop + rare->lastLineDrop;
	}
	return offset;
}

// Whether inline content follows `node` on its block's lines: a later
// inline-level sibling, or one after the inline boxes `node` ends. A block
// box ends the line itself.
static bool inlineContentFollows(const Node &node)
{
	const Tree &tree = Tree::instance();
	for (const Node *n = &node;;) {
		for (int next = n->next_sibling; next >= 0; next = tree.node(next).next_sibling) {
			const Node &sibling = tree.node(next);
			const ComputedStyle &style = sibling.computedStyle();
			if (isDisplayNone(style) || isOutOfFlowPosition(style.position) || style.float_side) continue;
			const bool collapsible = style.white_space == 0 || style.white_space == 1 || style.white_space == 4;
			if (sibling.type == NodeType::Text && collapsible && sibling.text.find_first_not_of(" \t\r\n\f") == std::string::npos) continue;
			return LayoutEngine::isCssInlineLevelBox(sibling) && LayoutEngine::isInlineLevelNode(sibling);
		}
		if (n->parent < 0) return false;
		const Node &parent = tree.node(n->parent);
		if (!LayoutEngine::isCssInlineLevelBox(parent) || !LayoutEngine::isInlineLevelNode(parent)) return false;
		n = &parent;
	}
}

InlineFlowMeasure TextRenderer::measureInlineFlow(const Node &node, int firstAvail, int contentWidth, bool atLineStart)
{
	InlineFlowMeasure out;
	const char *raw = node.text.c_str();
	if (!raw || !raw[0]) return out;
	// nowrap is a single line by definition, and an author-sized box wraps within
	// its own width — neither participates in the block's line boxes. pre does,
	// with lines only at its preserved newlines.
	if (node.computedStyle().white_space == 1) return out;
	const bool noSoftWrap = node.computedStyle().white_space == 2;
	if (!canFragmentInlineRuns(node)) return out;

	const GlyphAdvanceSource advance = advanceSourceForNode(node);
	if (!advance.valid || advance.lineAdvance <= 0) return out;

	std::string transformed;
	const char *text = textForNode(node, transformed);
	if (!text || !text[0]) return out;

	if (contentWidth < 1) contentWidth = 1;
	if (firstAvail < 0) firstAvail = 0;

	if (atLineStart && (node.computedStyle().white_space == 0 || node.computedStyle().white_space == 4)) {
		const int lead = leadingCollapsibleBytes(text);
		if (lead > 0) {
			const char *p = text;
			const char *end = text + lead;
			int width = 0;
			while (p < end)
			{
				const int cp = nextUtf8Codepoint(p);
				width += advance(cp, followingTextCodepoint(p));
			}
			out.firstLineIndentAdjust = -width;
		}
	}

	const char *p = text;
	int lineIndex = 0;
	while (*p) {
		const int budget = lineIndex == 0 ? (firstAvail - out.firstLineIndentAdjust) : contentWidth;
		const WrappedLine line = nextWrappedLine(p, noSoftWrap ? 32767 : budget < 1 ? 1 : budget, advance);
		if (line.consumedBytes <= 0) break;
		const int visible = line.width + (lineIndex == 0 ? out.firstLineIndentAdjust : 0);
		if (lineIndex == 0) {
			out.firstLineWidth = visible;
			if (node.computedStyle().white_space == 0 || node.computedStyle().white_space == 4) {
				const char *end = p + line.renderBytes;
				for (const char *glyph = p; glyph < end;) {
					const int cp = nextUtf8Codepoint(glyph);
					out.firstLineTrailingSpace =
						isWrappingSpace(cp)
							? out.firstLineTrailingSpace + advance(cp, glyph < end ? followingTextCodepoint(glyph) : 0)
							: 0;
				}
			}
		}
		out.lastLineWidth = visible;
		if (visible > out.maxLineWidth) out.maxLineWidth = visible;
		p += line.consumedBytes;
		lineIndex++;
	}
	// A preserved newline that ends the run also ends its last line box.
	out.endsWithBreak = node.computedStyle().white_space >= 2 && lineIndex > 0 && p > text && p[-1] == '\n' && inlineContentFollows(node);
	out.lineCount = lineIndex;
	out.lineAdvance = advance.lineAdvance;
	return out;
}

int TextRenderer::lineFirstWordWidth(const Node &node, int lineIndex, int firstLineWidth, int contentWidth)
{
	if (node.computedStyle().white_space == 1 || lineIndex < 0) return -1;
	const GlyphAdvanceSource advance = advanceSourceForNode(node);
	if (!advance.valid) return -1;
	std::string transformed;
	const char *text = textForNode(node, transformed);
	if (!text || !text[0]) return -1;
	const bool noSoftWrap = node.computedStyle().white_space == 2;
	const char *p = text;
	for (int line = 0; *p; ++line) {
		const int budget = line == 0 ? firstLineWidth : contentWidth;
		const WrappedLine wrapped = nextWrappedLine(p, noSoftWrap ? 32767 : std::max(1, budget), advance);
		if (wrapped.consumedBytes <= 0) break;
		if (line == lineIndex) {
			const char *q = p, *end = p + wrapped.renderBytes;
			while (q < end && isWrappingSpace(static_cast<unsigned char>(*q))) ++q;
			int width = 0;
			while (q < end) {
				const int cp = nextUtf8Codepoint(q);
				if (isWrappingSpace(cp)) break;
				width += advance(cp, q < end ? followingTextCodepoint(q) : 0);
			}
			return width;
		}
		p += wrapped.consumedBytes;
	}
	return -1;
}

int TextRenderer::firstUnbreakableWidth(const Node &node)
{
	std::string storage;
	const char *text = textForNode(node, storage);
	if (!text) return 0;
	if (node.computedStyle().white_space == 0 || node.computedStyle().white_space == 1 || node.computedStyle().white_space == 4)
		text += leadingCollapsibleBytes(text);
	const bool wrapping = node.computedStyle().white_space != 1 && node.computedStyle().white_space != 2;
	const char *end = text;
	while (*end) {
		const char *start = end;
		const int cp = nextUtf8Codepoint(end);
		if (cp == '\n' || (wrapping && isWrappingSpace(cp))) { end = start; break; }
		if (wrapping && canBreakAfter(cp)) break;
	}
	// Already normalized above.
	return measureSingleLineTextWidthForNode(node, std::string(text, end - text).c_str(), false);
}

int TextRenderer::minContentWidth(const Node &node, int *pendingWord)
{
	std::string storage;
	const char *text = textForNode(node, storage);
	const bool wrapping = node.computedStyle().white_space != 1 && node.computedStyle().white_space != 2;
	const char *start = text;
	int width = 0, current = pendingWord ? *pendingWord : 0;
	for (const char *p = text;; ++p) {
		if (!*p || *p == '\n' || (wrapping && (*p == ' ' || *p == '\t'))) {
			const std::string word(start, p - start);
			current += measureSingleLineTextWidthForNode(node, word.c_str(), false);
			width = std::max(width, current);
			if (!*p) { if (pendingWord) *pendingWord = current; break; }
			current = 0;
			start = p + 1;
		}
	}
	return width;
}

int TextRenderer::maxContentWidth(const Node &node)
{
	// The same unbounded measure remeasureContentBox gives natural-width text.
	return measureTextLayoutForNode(node, 0x4000).width;
}

const char *TextRenderer::prepareText(const char *text, int textTransform, int whiteSpace, std::string &storage)
{
	return textWithTransform(text, textTransform, storage, whiteSpace, collapsesWhiteSpace(whiteSpace) && hasCollapsibleWhitespace(text));
}

void TextRenderer::layout(int id, int avail_w)
{
	Node *n = &Tree::instance().nodes()[id];

	int content_w = avail_w - boxInset(n->computedStyle(), 1) - boxInset(n->computedStyle(), 3)
	              - n->computedStyle().margin[1] - n->computedStyle().margin[3];
	if (n->computedStyle().width != kUnset) content_w = contentSizeToBorderSize(n->computedStyle(), n->computedStyle().width, true) - boxInset(n->computedStyle(), 1) - boxInset(n->computedStyle(), 3);
	else if ((n->computedStyle().width_percent != kUnset || n->computedStyle().width_expression >= 0) && n->layout.width > 0) content_w = n->layout.width - boxInset(n->computedStyle(), 1) - boxInset(n->computedStyle(), 3);
	if (content_w < 0) content_w = 0;

	const TextLayoutMeasure measured = measureTextLayoutForNode(*n, content_w);
	n->layout.width = measured.width;
	n->layout.height = measured.height;
}

bool TextRenderer::remeasureContentBox(int id, bool keepBoxWidth, int maxContentWidth)
{
	Node &n = Tree::instance().nodes()[id];
	if (n.type != NodeType::Text) return false;
	// A run that continues a line box (inline_indent != 0) has a box its SIBLINGS
	// determine — its first line is short by the pen it inherited, and where it
	// ends decides where the next box starts. There is no re-measuring that in
	// isolation, so the scroll fast path leaves it alone; text_layout_stable stays
	// 0, so the settle frame's full layout reflows the line properly.
	if (n.layout.inline_indent != 0) return false;
	// keepBoxWidth: the box was cross-stretched by the layout engine (a block
	// span in a column flow fills the parent's content width), so its geometry
	// is independent of the string — re-wrap the new text within it and update
	// only the height. Otherwise same content-width sourcing as layout(): an
	// explicit width re-wraps within the fixed box; natural-width text hugs the
	// new content (the 0x4000 bound matches setText's bbox predictor).
	int content_w = 0x4000;
	if (keepBoxWidth) content_w = n.layout.width - boxInsets(n.computedStyle(), true);
	else if (n.computedStyle().width != kUnset) content_w = contentSizeToBorderSize(n.computedStyle(), n.computedStyle().width, true) - boxInset(n.computedStyle(), 1) - boxInset(n.computedStyle(), 3);
	else if ((n.computedStyle().width_percent != kUnset || n.computedStyle().width_expression >= 0) && n.layout.width > 0) content_w = n.layout.width - boxInset(n.computedStyle(), 1) - boxInset(n.computedStyle(), 3);
	// maxContentWidth: the width the parent's line leaves this box (a shrinkable
	// flex-row item, or a run in a block's inline line). Natural-width text wraps
	// within it instead of hugging a string longer than the line.
	if (maxContentWidth >= 0 && content_w > maxContentWidth) content_w = maxContentWidth;
	if (content_w < 0) content_w = 0;
	const TextLayoutMeasure measured = measureTextLayoutForNode(n, content_w);
	if (keepBoxWidth) {
		if (measured.height == n.layout.height) return false;
		n.layout.height = measured.height;
		return true;
	}
	if (measured.width == n.layout.width && measured.height == n.layout.height) return false;
	n.layout.width = measured.width;
	n.layout.height = measured.height;
	return true;
}

int TextRenderer::reflowToBoxWidth(int id)
{
	Node &n = Tree::instance().nodes()[id];
	const int content_w = std::max(1, n.layout.width - boxInsets(n.computedStyle(), true));
	const TextLayoutMeasure measured = measureTextLayoutForNode(n, content_w);
	n.layout.height = static_cast<int16_t>(std::min(measured.height, 32767));
	return measured.width;
}

void TextRenderer::drawWrapped(const DisplayCommand &command)
{
#if GEA_CSS_WRITING_MODE
	if (command.text.vertical) {
		TextDrawer::drawVertical(command);
		return;
	}
#endif
	TextDrawer::drawWrapped(command, nullptr, command.text.fontWeight, command.text.fontStretch);
}

void TextRenderer::drawWrapped(const char *text, int x, int y, int maxWidth, gea::framework::graphics::pixel::native_t color, float scale, int text_align, int containerWidth, int fontId, int textTransform, int lineHeight, int whiteSpace, int textOverflow, int maxHeight, int firstLineIndent, int fontWeight, int fontStretch, int alignLast, int lineLimit, int blockEllipsis, int ellipsisWidth, int emphasis, gea::framework::graphics::pixel::native_t emphasisColor, const BlockEllipsisStyle *ellipsisStyle)
{
	DisplayCommand command{};
	command.type = DisplayCommandType::DrawText;
	command.text.text = text;
	command.text.x = static_cast<int16_t>(x);
	command.text.y = static_cast<int16_t>(y);
	command.text.maxWidth = static_cast<int16_t>(maxWidth);
	command.text.color = color;
	command.text.scale = scale;
	command.text.align = static_cast<int8_t>(text_align);
	command.text.textTransform = static_cast<int8_t>(textTransform);
	command.text.lineHeight = static_cast<int16_t>(lineHeight);
	command.text.containerWidth = static_cast<int16_t>(containerWidth);
	command.text.fontId = static_cast<int16_t>(fontId);
	command.text.fontWeight = static_cast<int16_t>(fontWeight);
	command.text.fontStretch = static_cast<int16_t>(fontStretch);
	command.text.whiteSpace = static_cast<int8_t>(whiteSpace);
	command.text.textOverflow = static_cast<int8_t>(textOverflow);
	command.text.maxHeight = static_cast<int16_t>(maxHeight);
	command.text.firstLineIndent = static_cast<int16_t>(firstLineIndent);
	command.text.alignLast = static_cast<int8_t>(alignLast);
	command.text.lineLimit = static_cast<int16_t>(lineLimit);
	command.text.wrapDrop = command.text.lastLineDrop = 0;
	command.text.blockEllipsis = static_cast<uint16_t>(blockEllipsis);
	command.text.ellipsisWidth = static_cast<int16_t>(ellipsisWidth);
	command.text.emphasis = static_cast<uint8_t>(emphasis);
	command.text.emphasisColor = emphasisColor;
	if (ellipsisStyle) command.text.ellipsisStyle = *ellipsisStyle;
	command.text.textBytes = static_cast<uint16_t>(text ? saturatedTextBytes(std::strlen(text)) : 0);
	command.text.collapsible = hasCollapsibleWhitespace(text) ? 1 : 0;
	TextDrawer::drawWrapped(command, nullptr, fontWeight, fontStretch);
}

void TextRenderer::unionCoverageRow(const DisplayCommand &command, int screenY, int screenX,
                                    int width, std::uint8_t *outCoverage)
{
#if GEA_CSS_WRITING_MODE
	// Columns of turned glyphs add no text-clip coverage.
	if (command.text.vertical) return;
#endif
	TextDrawer::unionCoverageRow(command, screenY, screenX, width, outCoverage);
}

int TextRenderer::measureWidth(const char *text, int fontId, int fontSize, int textTransform)
{
	if (!text || !text[0]) return 0;
	// 32767 = no horizontal wrapping; we want the full single-line width
	// that the chosen font would render. Returning that as int16-safe.
	std::string transformed;
	const char *measureText = textWithTransform(text, textTransform, transformed, -1, false);
	const TextMeasure measured = TextMetrics::measure(measureText, 32767, fontId, fontSize);
	return measured.width;
}

int TextRenderer::measureHeight(const char *text, int fontId, int fontSize, int textTransform, int lineHeight)
{
	if (!text || !text[0]) return 0;
	std::string transformed;
	const char *measureText = textWithTransform(text, textTransform, transformed, -1, false);
	const TextMeasure measured = TextMetrics::measure(measureText, 32767, fontId, fontSize, lineHeight);
	return measured.height;
}

// CSS paints the background of an inline box split across lines on each line
// fragment, not over a rectangle. A wrapped run -- and the <span> around it --
// has a box as wide as every line it touches (see LayoutBox::inline_indent), so
// paint the colour here instead, one rectangle per line, measured and placed
// exactly as the DrawText command below draws that line. The run's own padding
// pads every fragment vertically, and only the first and last one sideways.
static void recordInlineLineBackgrounds(const Node &run, const Node &source, const char *text, int drawX, int drawY, int drawW,
                                        int containerW, int inlineIndent, uint8_t parentAlpha)
{
	const GlyphAdvanceSource advance = advanceSourceForNode(run);
	if (!advance.valid || advance.lineAdvance <= 0 || !text) return;
	const ComputedStyle &bg = source.computedStyle();
	const bool own = &source == &run;
	const int padT = own ? bg.padding[0] : 0, padR = own ? bg.padding[1] : 0;
	const int padB = own ? bg.padding[2] : 0, padL = own ? bg.padding[3] : 0;
	const uint8_t alpha = combineAlpha(parentAlpha, bg.bg_alpha);
	if (alpha != parentAlpha)
		appendAlphaCommand(alpha, source.layout.x, source.layout.y, source.layout.width, source.layout.height);
	// A negative indent is the trimmed leading whitespace: the line is drawn that
	// far left so its spaces fall outside the box. They carry no background.
	const int trimmed = inlineIndent < 0 ? -inlineIndent : 0;
	const auto paintLine = [&](int li, int lineWidth, bool last) {
		int x = (li == 0 ? drawX + inlineIndent : drawX) + alignedOffset(run.computedStyle().text_align, containerW, lineWidth);
		int w = lineWidth;
		if (li == 0) { x += trimmed - padL; w += padL - trimmed; }
		if (last) w += padR;
		const int y = drawY + li * advance.lineAdvance - padT;
		const int h = advance.lineAdvance + padT + padB;
		if (w <= 0) return;
		DisplayCommand *cmd = DisplayList::instance().append();
		if (!cmd) return;
		cmd->type = DisplayCommandType::FillRect;
		cmd->bx = x; cmd->by = y; cmd->bw = w; cmd->bh = h;
		cmd->fill.x = x; cmd->fill.y = y;
		cmd->fill.w = w; cmd->fill.h = h;
		cmd->fill.color = bg.bg_color;
	};
	bool painted = false;
#ifdef GEA_EMBEDDED_HAS_GENERATED_FONTS
	// The same breaks the draw uses, from the same cache entry: the draw that
	// follows reuses them instead of breaking the run a second time.
	if (advance.rasterized) {
		const ComputedStyle &rs = run.computedStyle();
		const int fontSize = rs.font_size > 0 ? rs.font_size : kBitmapFontHeight;
		if (const LineBreakCacheEntry *lines = cachedLineBreaks(text, saturatedTextBytes(std::strlen(text)), drawW, inlineIndent, rs.font_id, fontSize, advance.lineAdvance,
		                                                        rs.font_weight, rs.font_stretch, advance.font)) {
			for (int li = 0; li < lines->lineCount; li++) paintLine(li, lines->lineWidths[li], li == lines->lineCount - 1);
			painted = true;
		}
	}
#endif
	if (!painted) {
		const char *p = text;
		for (int li = 0; *p; li++) {
			const int budget = li == 0 ? drawW - inlineIndent : drawW;
			const WrappedLine line = nextWrappedLine(p, budget < 1 ? 1 : budget, advance);
			if (line.consumedBytes <= 0) break;
			paintLine(li, line.width, !p[line.consumedBytes]);
			p += line.consumedBytes;
		}
	}
	if (alpha != parentAlpha)
		appendAlphaCommand(parentAlpha, source.layout.x, source.layout.y, source.layout.width, source.layout.height);
}

#if GEA_CSS_LINE_CLAMP
// DrawText::blockEllipsis for a run whose last painted line ends a clamped
// block, and the room from its text origin `textX` to that line box's end.
// The ellipsis is styled after the line's root inline box (the nearest block
// ancestor) and follows the right edges of the inline boxes the run closes;
// `style` says so when that differs from continuing the run.
static uint16_t blockEllipsisCommand(const Node &run, int textX, int &width, BlockEllipsisStyle &style)
{
	const Tree &tree = Tree::instance();
	const Node *root = nullptr;
	int inset = 0;
	bool closes = true;
	for (int child = static_cast<int>(&run - tree.nodes()), ancestor = run.parent; ancestor >= 0; child = ancestor, ancestor = tree.node(ancestor).parent) {
		const Node &box = tree.node(ancestor);
		const bool inlineBox = LayoutEngine::isCssInlineLevelBox(box) && LayoutEngine::isInlineLevelNode(box);
		if (!root && inlineBox) {
			// A box with content after the run continues past the clamp point,
			// so this line holds a slice of it without its right edge.
			for (int next = tree.node(child).next_sibling; next >= 0 && closes; next = tree.node(next).next_sibling) {
				const Node &sibling = tree.node(next);
				if (sibling.type != NodeType::Text || sibling.text.find_first_not_of(" \t\r\n\f") != std::string::npos) closes = false;
			}
			if (closes) inset += boxInset(box.computedStyle(), 1) + box.computedStyle().margin[1];
		} else if (!root) {
			root = &box;
		}
		if (!(rstyle(box.computedStyle()).line_clamp_flags & 1)) continue;
		const int right = box.layout.x + box.layout.width - boxInset(box.computedStyle(), 1);
		width = std::max(0, std::min(32767, right - textX));
		// An inline-level clamp container is its own line's root box.
		const ComputedStyle &rootStyle = (root ? *root : box).computedStyle(), &runStyle = run.computedStyle();
		const bool restyled = rootStyle.font_id != runStyle.font_id || rootStyle.font_size != runStyle.font_size ||
		                      rootStyle.text_color != runStyle.text_color;
		if ((restyled || inset > 0) && rootStyle.font_size > 0)
			style = {rootStyle.font_id, rootStyle.font_size, static_cast<int16_t>(std::min(inset, 32767)), rootStyle.text_color};
		return rstyle(box.computedStyle()).block_ellipsis ? rstyle(box.computedStyle()).block_ellipsis : kAutoBlockEllipsis;
	}
	return 0;
}
#endif

// DrawText::alignLast for a run: -1 unless text-align-last moves some line.
static int8_t textAlignLastCommand(const Node &node)
{
	const int last = node.computedStyle().text_align_last - 1;
	if (last < 0 || last == LayoutEngine::physicalTextAlign(node)) return -1;
	const bool endsParagraph = LayoutEngine::endsFormattingLine(static_cast<int>(&node - Tree::instance().nodes()));
	return static_cast<int8_t>(last | (endsParagraph ? 4 : 0));
}

void GEA_TEXT_HOT_SRAM TextRenderer::record(const Node &node, uint8_t parentAlpha)
{
	const Node *n = &node;
	if (n->type != NodeType::Text || n->text.empty()) return;

#if GEA_CSS_FIRST_LINE
	// A first-line background belongs to the inline fragment, not the block's
	// entire width. Layout records this run's first line box/advance only when an
	// ancestor has a resolved ::first-line background. Emit it before the text
	// command so the glyphs remain painted above the inline background.
	const int textNodeId = static_cast<int>(n - Tree::instance().nodes());
	const NodeRareData *textRare = rareDataFor(textNodeId);
	const NodeRareData *lineStyleRare = nullptr;
	for (int ancestor = n->parent; ancestor >= 0 && ancestor < Tree::instance().nodeCount();
	     ancestor = Tree::instance().node(ancestor).parent) {
		const NodeRareData *candidate = rareDataFor(ancestor);
		if (candidate && candidate->firstLineBackground.hasColor) {
			lineStyleRare = candidate;
			break;
		}
	}
	if (textRare && textRare->firstLineFragment.valid && lineStyleRare &&
	    lineStyleRare->firstLineBackground.lineValid &&
	    textRare->firstLineFragment.width > 0 && textRare->firstLineFragment.height > 0 &&
	    lineStyleRare->firstLineBackground.alpha > 0) {
		const auto &fragment = textRare->firstLineFragment;
		const auto &background = lineStyleRare->firstLineBackground;
		const uint8_t backgroundAlpha = combineAlpha(parentAlpha, background.alpha);
		int fragmentX = fragment.x;
		int fragmentY = fragment.y;
		const Tree &tree = Tree::instance();
		if (fragment.contextNode >= 0 && fragment.contextNode < tree.nodeCount()) {
			fragmentX += tree.node(fragment.contextNode).layout.x;
			fragmentY += tree.node(fragment.contextNode).layout.y;
		}
		int ownerId = -1;
		for (int ancestor = n->parent; ancestor >= 0 && ancestor < tree.nodeCount();
		     ancestor = tree.node(ancestor).parent) {
			const NodeRareData *candidate = rareDataFor(ancestor);
			if (candidate && &candidate->firstLineBackground == &lineStyleRare->firstLineBackground) {
				ownerId = ancestor;
				break;
			}
		}
		const bool onOwnerFirstLine = ownerId >= 0 && background.lineContextNode >= 0 &&
		    background.lineContextNode < tree.nodeCount() &&
		    fragmentY == tree.node(background.lineContextNode).layout.y + background.lineY;
		if (onOwnerFirstLine) {
		int16_t xs[4], ys[4];
		ViewRenderer::transformedRectCorners(*n, false, fragmentX, fragmentY,
		                                     fragment.width, fragment.height, xs, ys);
		int bx0, by0, bx1, by1;
		boundsFromCorners(xs, ys, &bx0, &by0, &bx1, &by1);
		if (backgroundAlpha != parentAlpha)
			appendAlphaCommand(backgroundAlpha, bx0, by0, bx1 - bx0 + 1, by1 - by0 + 1);
		DisplayCommand *fill = DisplayList::instance().append();
		if (fill) {
			fill->type = DisplayCommandType::FillQuad;
			fill->bx = bx0; fill->by = by0;
			fill->bw = bx1 - bx0 + 1; fill->bh = by1 - by0 + 1;
			fill->quad.x0 = xs[0]; fill->quad.y0 = ys[0];
			fill->quad.x1 = xs[1]; fill->quad.y1 = ys[1];
			fill->quad.x2 = xs[2]; fill->quad.y2 = ys[2];
			fill->quad.x3 = xs[3]; fill->quad.y3 = ys[3];
			fill->quad.lx = static_cast<int16_t>(fragmentX); fill->quad.ly = static_cast<int16_t>(fragmentY);
			fill->quad.lw = fragment.width; fill->quad.lh = fragment.height;
			fill->quad.aux = 0;
			fill->quad.color = background.color;
			fill->quad.reprojectMode = 1;
		}
		if (backgroundAlpha != parentAlpha)
			appendAlphaCommand(parentAlpha, bx0, by0, bx1 - bx0 + 1, by1 - by0 + 1);
		}
	}


#endif
	// Physical alignment. A line the inline layout already aligned as a whole
	// draws start-aligned inside this run's box.
	const bool lineAligned = (n->render.inline_baseline & 2) != 0;
	const int textAlign = lineAligned ? 0 : LayoutEngine::physicalTextAlign(*n);
	int x = n->layout.x;
	int y = n->layout.y;
	int w = n->layout.width;
	int h = n->layout.height;
	// Empty bounds are not a transform. Hidden-overflow text in an empty
	// content box has no paintable pixels and must not emit projected ink.
	if ((w <= 0 && overflowX(n->computedStyle())) || (h <= 0 && overflowY(n->computedStyle()))) return;
	int tx = x + boxInset(n->computedStyle(), 3);
	int ty = y + boxInset(n->computedStyle(), 0);
	int tw = w - boxInset(n->computedStyle(), 1) - boxInset(n->computedStyle(), 3);
	if (tw < 0) tw = 0;
	float textScale = n->computedStyle().font_size > 0 ? static_cast<float>(n->computedStyle().font_size) / kBitmapFontHeight : 1.0f;

	int bx = x;
	int by = y;
	int bw = w;
	int bh = h;
	int drawX = tx;
	int drawY = ty;
	int drawW = tw;
	int containerW = tw;
	int commandLineHeight = n->computedStyle().line_height;
	int transformedX0 = x;
	int transformedY0 = y;
	int transformedX1 = x + w - 1;
	int transformedY1 = y + h - 1;
	ViewRenderer::transformedBounds(*n, false, &transformedX0, &transformedY0, &transformedX1, &transformedY1);
	bool transformed =
	    transformedX0 != x ||
	    transformedY0 != y ||
	    transformedX1 != x + w - 1 ||
	    transformedY1 != y + h - 1;
	if (transformed) {
		float translateX = 0.0f;
		float translateY = 0.0f;
		if (currentTransformChainIsPureTranslate(*n, &translateX, &translateY)) {
			x = translateCoord(x, translateX);
			y = translateCoord(y, translateY);
			tx = translateCoord(tx, translateX);
			ty = translateCoord(ty, translateY);
			bx = x;
			by = y;
			drawX = tx;
			drawY = ty;
			transformed = false;
		}
	}
	std::string transformedText;
	const char *measureText = textForNode(*n, transformedText);
#ifdef GEA_EMBEDDED_HAS_GENERATED_FONTS
	if (transformed && recordProjectedRasterText(*n, measureText, parentAlpha, tx, ty, tw)) return;
#endif
	if (transformed && transformedX1 >= transformedX0 && transformedY1 >= transformedY0) {
		const int projectedW = transformedX1 - transformedX0 + 1;
		const int projectedH = transformedY1 - transformedY0 + 1;
		const int contentH = h - boxInset(n->computedStyle(), 0) - boxInset(n->computedStyle(), 2);
		const int centerX = transformedX0 + projectedW / 2;
		const int centerY = transformedY0 + projectedH / 2;
		float projectedScaleX = tw > 0 ? static_cast<float>(projectedW) / static_cast<float>(tw) : 1.0f;
		float projectedScaleY = 1.0f;
		if (contentH > 0) {
			projectedScaleY = static_cast<float>(projectedH) / static_cast<float>(contentH);
		}
		float projectedScale = projectedScaleX < projectedScaleY ? projectedScaleX : projectedScaleY;
		projectedScale = clampFloat(projectedScale, 0.35f, 1.35f);
		textScale *= projectedScale;
		const int projectedFontSize = static_cast<int>(textScale * kBitmapFontHeight + 0.5f);
		const int projectedLineHeight = n->computedStyle().line_height > 0
		                                  ? static_cast<int>(static_cast<float>(n->computedStyle().line_height) * projectedScale + 0.5f)
		                                  : 0;
		commandLineHeight = projectedLineHeight;
		const TextMeasure projectedMeasure =
		    TextMetrics::measure(measureText, 32767, n->computedStyle().font_id, projectedFontSize, projectedLineHeight, n->computedStyle().font_weight, n->computedStyle().font_stretch);
		drawW = projectedMeasure.width > 0 ? projectedMeasure.width : projectedW;
		const int drawH = projectedMeasure.height > 0 ? projectedMeasure.height : (contentH > 0 ? contentH : projectedH);
		containerW = drawW;
		drawX = centerX - drawW / 2;
		drawY = centerY - drawH / 2;
		if (drawY < transformedY0) drawY = transformedY0;
		const int drawX1 = drawX + drawW - 1;
		const int drawY1 = drawY + drawH - 1;
		const int pad = 2;
		bx = drawX - pad;
		by = drawY - pad;
		bw = drawX1 - drawX + 1 + pad * 2;
		bh = drawY1 - drawY + 1 + pad * 2;
#ifdef GEA_EMBEDDED_HAS_GENERATED_FONTS
		if (n->computedStyle().font_id >= 0) {
			const int commandFontSize = static_cast<int>(textScale * kBitmapFontHeight + 0.5f);
			int ix0 = 0;
			int iy0 = 0;
			int ix1 = -1;
			int iy1 = -1;
			if (rasterizedTextInkBounds(measureText,
			                            drawW,
			                            textAlign,
			                            containerW,
			                            n->computedStyle().font_id,
			                            commandFontSize,
			                            commandLineHeight,
			                            &ix0,
			                            &iy0,
			                            &ix1,
			                            &iy1,n->computedStyle().font_weight,n->computedStyle().font_stretch)) {
				const int inkPad = 2;
				bx = drawX + ix0 - inkPad;
				by = drawY + iy0 - inkPad;
				bw = ix1 - ix0 + 1 + inkPad * 2;
				bh = iy1 - iy0 + 1 + inkPad * 2;
			}
		}
#endif
	}

	const bool noWrap = n->computedStyle().white_space == 1;
	const bool noSoftWrap = noWrap || n->computedStyle().white_space == 2;
	// Inline continuation (see LayoutBox::inline_indent): line 0 starts at
	// `drawX + inlineIndent`, every later line at `drawX`. The tight ink/paint
	// bounds below all assume one origin for the whole run, so an indented run
	// keeps the full box as its command bound — conservative, and the only cost
	// is a slightly larger dirty rect for the handful of runs that continue a
	// line box. A negative indent (the leading-whitespace trim) reaches left of
	// the box, so widen for it.
	const int inlineIndent = transformed ? 0 : n->layout.inline_indent;
	if (inlineIndent < 0) {
		bx += inlineIndent;
		bw -= inlineIndent;
	}
	if (!transformed && inlineIndent == 0) {
		const int commandFontSize = static_cast<int>(textScale * kBitmapFontHeight + 0.5f);
		const TextMeasure paintMeasure =
		    TextMetrics::measure(measureText, noSoftWrap ? 32767 : drawW, n->computedStyle().font_id, commandFontSize, commandLineHeight, n->computedStyle().font_weight, n->computedStyle().font_stretch);
		if (paintMeasure.width > 0 && paintMeasure.height > 0) {
			// CSS: a flex container's bare text becomes an anonymous flex item, so
			// align-items centers (or end-aligns) it on the cross axis. This node
			// draws its own run top-anchored otherwise, which made
			// `display:flex; align-items:center` on a childless span a no-op — apps
			// had to fake it with line-height. Row-direction flex only (the cross
			// axis is vertical there); a child-bearing flex container aligns its
			// child BOXES through layout as before.
			if (n->computedStyle().display == kDisplayFlex && n->first_child < 0 &&
			    usesRowLayout(n->computedStyle())) {
				const int contentH = h - boxInset(n->computedStyle(), 0) - boxInset(n->computedStyle(), 2);
				const int slack = contentH - paintMeasure.height;
#if GEA_CSS_FLEX_WRAP
                const bool reverseCrossAxis = (n->computedStyle().flex_wrap & 3) == 2;
#else
                constexpr bool reverseCrossAxis = false;
#endif
                const int alignment = usedAlignment(n->computedStyle().align_items, slack, reverseCrossAxis);
				if (alignment == 1) drawY += slack / 2;
				else if (alignment == 2) drawY += slack;
			}
			// nowrap truncates/clips the run to the content box, so the painted
			// width never exceeds drawW even though the unbounded measure may.
			int paintWidth = paintMeasure.width;
			if (noWrap && paintWidth > drawW) paintWidth = drawW;
#ifdef GEA_EMBEDDED_HAS_GENERATED_FONTS
			if (n->computedStyle().font_id >= 0) {
				gea::framework::graphics::RasterizedFont font =
				    gea::framework::graphics::FontRegistry::rasterizedFamily(n->computedStyle().font_id, commandFontSize,n->computedStyle().font_weight,n->computedStyle().font_stretch);
				const int lineAdvance = commandLineHeight > 0 ? commandLineHeight : (font.valid() ? font.lineHeight() : 0);
				const bool singleLine = font.valid() &&
				                        std::strchr(measureText, '\n') == nullptr &&
				                        paintMeasure.height <= lineAdvance;
				// Ink centring moves the whole line box so the font's ink sits centred
				// in the line advance. That is right for a run that owns its line and
				// wrong for one that shares it, where the inline flow has already
				// placed a baseline every box on the line must draw at. See
				// RenderState::inline_baseline.
				if (singleLine && !n->render.inline_baseline) {
					drawY += rasterizedSingleLineInkCenterOffsetY(measureText,
					                                              textAlign,
					                                              containerW,
					                                              n->computedStyle().font_id,
					                                              commandFontSize,
					                                              commandLineHeight,n->computedStyle().font_weight,n->computedStyle().font_stretch);
				}
			}
#endif
			const int xOffset = alignedOffset(textAlign, containerW, paintWidth);
			int paintX0 = drawX + xOffset;
			int paintY0 = drawY;
			int paintX1 = paintX0 + paintWidth - 1;
			int paintY1 = paintY0 + paintMeasure.height - 1;
#ifdef GEA_EMBEDDED_HAS_GENERATED_FONTS
			if (n->computedStyle().font_id >= 0) {
				int ix0 = 0;
				int iy0 = 0;
				int ix1 = -1;
				int iy1 = -1;
				if (rasterizedTextInkBounds(measureText,
				                            noSoftWrap ? 32767 : drawW,
				                            textAlign,
				                            containerW,
				                            n->computedStyle().font_id,
				                            commandFontSize,
				                            commandLineHeight,
				                            &ix0,
				                            &iy0,
				                            &ix1,
				                            &iy1,n->computedStyle().font_weight,n->computedStyle().font_stretch)) {
					// A nowrap run may be clipped/ellipsized horizontally, so its
					// unbounded ink X extent is not a valid command bound. Its Y ink
					// extent is still exact, however, and is essential when CSS
					// line-height is shorter than the raster font's line height. The
					// previous line-box bound missed the bottom 4-5 rows of large
					// compressed text (weather's 20 -> 17 temperature left residue).
					if (!noWrap) paintX0 = drawX + ix0;
					paintY0 = drawY + iy0;
					if (!noWrap) paintX1 = drawX + ix1;
					paintY1 = drawY + iy1;
				}
			}
#endif
			const int pad = 2;
			bx = paintX0 - pad;
			by = paintY0 - pad;
			bw = paintX1 - paintX0 + 1 + pad * 2;
			bh = paintY1 - paintY0 + 1 + pad * 2;
		}
	}

	// TEMPORARY BASELINE INSTRUMENTATION (env-gated) — remove before landing.
	if (std::getenv("GEA_TEXT_BASELINE_DEBUG") && n->computedStyle().font_id >= 0) {
		const int dbgFontSize = static_cast<int>(textScale * kBitmapFontHeight + 0.5f);
		gea::framework::graphics::RasterizedFont dbgFont =
		    gea::framework::graphics::FontRegistry::rasterizedFamily(n->computedStyle().font_id, dbgFontSize,n->computedStyle().font_weight,n->computedStyle().font_stretch);
		const int fontLH = dbgFont.valid() ? dbgFont.lineHeight() : -1;
		const int asc = dbgFont.valid() ? dbgFont.ascender() : -1;
		const int lineAdv = commandLineHeight > 0 ? commandLineHeight : fontLH;
		const int lineBoxOff = commandLineHeight > 0 ? (lineAdv - fontLH) / 2 : 0;
		int inkOff = 0;
#ifdef GEA_EMBEDDED_HAS_GENERATED_FONTS
		const int genFonts = 1;
		inkOff = rasterizedSingleLineInkCenterOffsetY(measureText, textAlign, containerW,
		                                             n->computedStyle().font_id, dbgFontSize, commandLineHeight,n->computedStyle().font_weight,n->computedStyle().font_stretch);
#else
		const int genFonts = 0;
#endif
		char preview[29];
		int pi = 0;
		for (const char *p = n->text.c_str(); *p && pi < 28; ++p)
			preview[pi++] = (*p == '\n') ? ' ' : *p;
		preview[pi] = '\0';
		std::printf("[baseline] gen=%d '%s' font=%d size=%d asc=%d fontLH=%d cssLH=%d "
		            "box=(%d,%d,%dx%d) ty=%d drawY=%d inkOff=%d lineBoxOff=%d baselineY=%d\n",
		            genFonts, preview, n->computedStyle().font_id, dbgFontSize, asc, fontLH,
		            n->computedStyle().line_height, n->layout.x, n->layout.y, n->layout.width,
		            n->layout.height, ty, drawY, inkOff, lineBoxOff, drawY + lineBoxOff + asc);
		std::fflush(stdout);
	}


	if (n->render.inline_fragmented && !transformed) {
		if (n->parent >= 0) {
			const Node &wrapper = Tree::instance().node(n->parent);
			if (wrapper.render.inline_fragmented && wrapper.type == NodeType::View && wrapper.computedStyle().has_bg &&
			    wrapper.computedStyle().bg_alpha > 0)
				recordInlineLineBackgrounds(*n, wrapper, measureText, drawX, drawY, drawW, containerW, inlineIndent, parentAlpha);
		}
		if (n->computedStyle().bg_alpha > 0 && paintsOnlyBackgroundColor(*n))
			recordInlineLineBackgrounds(*n, *n, measureText, drawX, drawY, drawW, containerW, inlineIndent, parentAlpha);
	}

	const int8_t alignLast = transformed || lineAligned ? -1 : textAlignLastCommand(*n);
	// The bounds above assume text-align for every line; realigned lines may
	// sit anywhere across the content box.
	if (alignLast >= 0) {
		const int right = std::max(bx + bw, drawX + containerW + 2);
		bx = std::min(bx, drawX - 2);
		bw = right - bx;
	}

	int ellipsisWidth = 0;
	BlockEllipsisStyle ellipsisStyle{};
#if GEA_CSS_LINE_CLAMP
	const uint16_t blockEllipsis = !transformed && (n->layout.line_clamp_hidden & 2)
	    ? blockEllipsisCommand(*n, n->layout.x + boxInset(n->computedStyle(), 3), ellipsisWidth, ellipsisStyle) : 0;
#else
	const uint16_t blockEllipsis = 0;
#endif
#if GEA_CSS_TEXT_EMPHASIS
	// Emphasis marks sit above (or below) the glyph box, up to half an em.
	if (n->computedStyle().text_emphasis & 7) {
		const int reach = n->computedStyle().font_size;
		if (n->computedStyle().text_emphasis & 0x10) bh += reach;
		else { by -= reach; bh += reach; }
	}
#endif
	// The ellipsis may reach past the run's own box to the end of its line.
	if (blockEllipsis) {
		const int right = std::max(bx + bw, drawX + ellipsisWidth + 2);
		bx = std::min(bx, drawX - 2);
		bw = right - bx;
	}

	const uint8_t effectiveAlpha = combineAlpha(parentAlpha, glyphFillAlpha(n->computedStyle()));
	if (effectiveAlpha != parentAlpha) appendAlphaCommand(effectiveAlpha, bx, by, bw, bh);

	DisplayCommand *cmd = DisplayList::instance().append();
	if (!cmd) {
		if (effectiveAlpha != parentAlpha) appendAlphaCommand(parentAlpha, bx, by, bw, bh);
		return;
	}
	cmd->type = DisplayCommandType::DrawText;
	cmd->bx = bx; cmd->by = by; cmd->bw = bw; cmd->bh = bh;
	cmd->text.text = n->text.c_str();
	cmd->text.textBytes = static_cast<uint16_t>(saturatedTextBytes(n->text.size()));
	cmd->text.collapsible = n->text.collapsible() ? 1 : 0;
	cmd->text.vertical = 0;
	cmd->text.x = drawX; cmd->text.y = drawY;
	cmd->text.maxWidth = drawW;
	cmd->text.color = glyphFillColor(n->computedStyle());
	cmd->text.scale = textScale;
	cmd->text.align = static_cast<int8_t>(textAlign);
	cmd->text.textTransform = n->computedStyle().text_transform;
	cmd->text.lineHeight = commandLineHeight;
	cmd->text.containerWidth = containerW;
	cmd->text.fontId = n->computedStyle().font_id;
	cmd->text.fontWeight=n->computedStyle().font_weight;cmd->text.fontStretch=n->computedStyle().font_stretch;
	cmd->text.whiteSpace = n->computedStyle().white_space;
	cmd->text.textOverflow = n->computedStyle().text_overflow;
	cmd->text.firstLineIndent = static_cast<int16_t>(inlineIndent);
	cmd->text.alignLast = alignLast;
	cmd->text.lineLimit = n->layout.line_clamp_lines;
	{
		const NodeRareData *rare = rareDataFor(static_cast<int>(n - Tree::instance().nodes()));
		cmd->text.wrapDrop = static_cast<uint8_t>(rare ? std::clamp<int>(rare->wrapDrop, 0, 255) : 0);
		cmd->text.lastLineDrop = static_cast<uint8_t>(rare ? std::clamp<int>(rare->lastLineDrop, 0, 255) : 0);
	}
	cmd->text.blockEllipsis = blockEllipsis;
	cmd->text.ellipsisWidth = static_cast<int16_t>(ellipsisWidth);
	cmd->text.ellipsisStyle = ellipsisStyle;
#if GEA_CSS_TEXT_EMPHASIS
	cmd->text.emphasis = (n->computedStyle().text_emphasis & 7) ? n->computedStyle().text_emphasis : 0;
	cmd->text.emphasisColor = (n->computedStyle().text_emphasis & 0x60) == 0x20 ? n->computedStyle().text_emphasis_color : n->computedStyle().text_color;
#else
	cmd->text.emphasis = 0;
	cmd->text.emphasisColor = 0;
#endif
	{
		const int contentH = h - boxInset(n->computedStyle(), 0) - boxInset(n->computedStyle(), 2);
		cmd->text.maxHeight = static_cast<int16_t>(contentH > 0 ? (contentH > 32767 ? 32767 : contentH) : 0);
	}

	// Text decoration — paint a horizontal line on top of the glyph row.
	// We approximate via font size (no font-metric introspection available
	// cross-platform): line-through sits a little below the em-box midpoint,
	// underline sits near the baseline, and thickness scales with the text.
	// The width matches the measured text width so the line doesn't extend
	// past the actual glyphs.
	if (n->computedStyle().text_decoration != 0 && !n->text.empty()) {
		const int fontSize = n->computedStyle().font_size > 0 ? n->computedStyle().font_size : kBitmapFontHeight;
		const int lineWidth = TextMetrics::measure(measureText, tw, n->computedStyle().font_id, n->computedStyle().font_size, 0, n->computedStyle().font_weight, n->computedStyle().font_stretch).width;
		const int lineHeight = textDecorationThickness(fontSize);
		const int lineY = textDecorationY(ty, fontSize, lineHeight, n->computedStyle().text_decoration);
		DisplayCommand *deco = DisplayList::instance().append();
		if (deco) {
			deco->type = DisplayCommandType::FillRect;
			deco->textDecorationInk = true;
			deco->bx = x; deco->by = y; deco->bw = w; deco->bh = h;
			deco->fill.x = tx;
			deco->fill.y = lineY;
			deco->fill.w = lineWidth;
			deco->fill.h = lineHeight;
			deco->fill.color = n->computedStyle().text_color;
		}
	}

	if (effectiveAlpha != parentAlpha) appendAlphaCommand(parentAlpha, bx, by, bw, bh);
}

#if GEA_CSS_WRITING_MODE
// A run its vertical flow transposed (RenderState::vertical_flow): the box is
// physical, the lines are columns across it and the inline axis runs down.
// Decorations, emphasis marks, clamps and ellipses are horizontal-only.
__attribute__((noinline)) void TextRenderer::recordVertical(const Node &node, uint8_t parentAlpha)
{
	const ComputedStyle &style = node.computedStyle();
	const int x = node.layout.x, y = node.layout.y, w = node.layout.width, h = node.layout.height;
	if (node.text.empty() || w <= 0 || h <= 0) return;
	// Glyphs taller than the line advance reach past the columns.
	const int pad = 2 + std::max(0, static_cast<int>(style.font_size) - style.line_height);
	const int bx = x - pad, by = y - pad, bw = w + 2 * pad, bh = h + 2 * pad;
	const uint8_t alpha = combineAlpha(parentAlpha, glyphFillAlpha(style));
	if (alpha != parentAlpha) appendAlphaCommand(alpha, bx, by, bw, bh);
	if (DisplayCommand *cmd = DisplayList::instance().append()) {
		cmd->type = DisplayCommandType::DrawText;
		cmd->bx = bx; cmd->by = by; cmd->bw = bw; cmd->bh = bh;
		cmd->text.text = node.text.c_str();
		cmd->text.textBytes = static_cast<uint16_t>(saturatedTextBytes(node.text.size()));
		cmd->text.collapsible = node.text.collapsible() ? 1 : 0;
		cmd->text.vertical = node.render.vertical_flow;
		// Lines stack from the content box's left edge (vertical-lr) or its
		// right edge (vertical-rl); each starts at its top.
		cmd->text.x = static_cast<int16_t>(node.render.vertical_flow == 1 ? x + boxInset(style, 3) : x + w - boxInset(style, 1));
		cmd->text.y = static_cast<int16_t>(y + boxInset(style, 0));
		cmd->text.maxWidth = static_cast<int16_t>(std::max(0, h - boxInsets(style, false)));
		cmd->text.containerWidth = cmd->text.maxWidth;
		cmd->text.color = glyphFillColor(style);
		cmd->text.scale = style.font_size > 0 ? static_cast<float>(style.font_size) / kBitmapFontHeight : 1.0f;
		cmd->text.align = static_cast<int8_t>((node.render.inline_baseline & 2) ? 0 : LayoutEngine::physicalTextAlign(node));
		cmd->text.textTransform = style.text_transform;
		cmd->text.lineHeight = style.line_height;
		cmd->text.fontId = style.font_id;
		cmd->text.whiteSpace = style.white_space;
		cmd->text.textOverflow = 0;
		cmd->text.maxHeight = 0;
		cmd->text.firstLineIndent = node.layout.inline_indent;
		cmd->text.alignLast = -1;
		cmd->text.lineLimit = 0;
		cmd->text.wrapDrop = cmd->text.lastLineDrop = 0;
		cmd->text.blockEllipsis = 0;
		cmd->text.ellipsisWidth = 0;
		cmd->text.ellipsisStyle = {};
		cmd->text.emphasis = 0;
		cmd->text.emphasisColor = 0;
	}
	if (alpha != parentAlpha) appendAlphaCommand(parentAlpha, bx, by, bw, bh);
}

namespace {

// Breaks lines as the horizontal drawers do, at the run's inline size, and
// lays each out as a column: the next one to its right (vertical-lr) or left
// (vertical-rl). paint(cp, pen, right, clipY0, clipY1) draws one glyph turned
// a quarter clockwise, its line box's top edge on x `right`, its start on y `pen`.
template <class Advance, class Paint>
void TextDrawer::drawVerticalLines(const DisplayCommand &command, const char *text, int glyphHeight, int spaceAdvance, Advance advance, Paint paint)
{
	const int whiteSpace = command.text.whiteSpace;
	const int maxWidth = whiteSpace == 1 || whiteSpace == 2 ? 32767 : command.text.maxWidth;
	const int indent = command.text.firstLineIndent;
	const int lineAdvance = command.text.lineHeight > 0 ? command.text.lineHeight : glyphHeight;
	const int align = command.text.align;
	int clipX0, clipY0, clipX1, clipY1;
	gea::platform::display::Display::clip(&clipX0, &clipY0, &clipX1, &clipY1);
	const char *p = text;
	for (int line = 0; *p; ++line) {
		const WrappedLine wrapped = nextWrappedLine(p, std::max(1, line == 0 ? maxWidth - indent : maxWidth), advance);
		if (wrapped.consumedBytes <= 0) break;
		const int column = command.text.vertical == 1 ? command.text.x + line * lineAdvance : command.text.x - (line + 1) * lineAdvance;
		// Where the line box's top edge lands once it is turned.
		const int right = column + lineAdvance - 1;
		if (column <= clipX1 && right >= clipX0) {
			const int hanging = align ? hangingSpaceWidth(p, wrapped.renderBytes, spaceAdvance) : 0;
			const int trimmed = line == 0 && indent < 0 ? -indent : 0;
			int pen = command.text.y + (line == 0 ? indent : 0) + alignedOffset(align, command.text.containerWidth, wrapped.width - hanging - trimmed);
			const char *end = p + wrapped.renderBytes;
			for (const char *q = p; q < end && *q;) {
				const int cp = nextUtf8Codepoint(q);
				const int following = q < end ? followingTextCodepoint(q) : 0;
				paint(cp, pen, right, clipY0, clipY1);
				pen += advance(cp, following);
			}
		}
		p += wrapped.consumedBytes;
	}
}

// A turned glyph goes out through one drawImage per tile of this many pixels,
// not a fillRect per span. One bank per render core: both may replay at once.
constexpr int kTurnedGlyphTilePixels = 256;
struct TurnedGlyphTile {
	gea::framework::graphics::pixel::native_t color[kTurnedGlyphTilePixels];
	std::uint8_t coverage[kTurnedGlyphTilePixels];
};
TurnedGlyphTile gTurnedGlyphTiles[2];

// Paints a glyph `rows` tall and `columns` wide turned a quarter clockwise,
// its turned top-left at (x, y): glyph row r lands rows - 1 - r px right of x,
// column c on y + c. coverage(r, c) is the glyph's own coverage. Tiles take
// whole turned rows; columns outside the clip are skipped, drawImage clips x.
template <class Coverage>
void blitTurnedGlyph(TurnedGlyphTile &tile, int x, int y, int rows, int columns, int clipY0, int clipY1, Coverage coverage)
{
	for (int r0 = 0; r0 < rows; r0 += kTurnedGlyphTilePixels) {
		const int width = std::min(kTurnedGlyphTilePixels, rows - r0);
		const int band = kTurnedGlyphTilePixels / width;
		for (int c0 = std::max(0, clipY0 - y); c0 < columns && y + c0 <= clipY1; c0 += band) {
			const int c1 = std::min({columns, c0 + band, clipY1 - y + 1});
			std::uint8_t *out = tile.coverage;
			for (int c = c0; c < c1; ++c, out += width)
				for (int r = r0; r < r0 + width; ++r) out[r0 + width - 1 - r] = coverage(r, c);
			gea::platform::display::Display::blitImage(tile.color, tile.coverage, width, c1 - c0, x + rows - r0 - width, y + c0);
		}
	}
}

// Paints the run's lines as columns of glyphs turned a quarter clockwise, with
// the run's font, or the 8x16 bitmap font scaled as measureBitmap lays it out.
// The display's alpha applies to every tile as it is.
__attribute__((noinline)) void TextDrawer::drawVertical(const DisplayCommand &command)
{
	std::string transformed;
	const char *text = textWithTransform(command.text.text, command.text.textTransform, transformed, command.text.whiteSpace,
	                                     command.text.collapsible != 0);
	if (!text || !text[0]) return;
	TurnedGlyphTile &tile = gTurnedGlyphTiles[gea_current_render_core() & 1];
	std::fill_n(tile.color, kTurnedGlyphTilePixels, command.text.color);
	const bool hangSpaces = command.text.align && (command.text.whiteSpace == 0 || command.text.whiteSpace == 4);
#ifdef GEA_EMBEDDED_HAS_GENERATED_FONTS
	const int fontSize = static_cast<int>(command.text.scale * kBitmapFontHeight + 0.5f);
	const gea::framework::graphics::RasterizedFont font =
	    gea::framework::graphics::FontRegistry::rasterizedFamily(command.text.fontId, fontSize);
	if (command.text.fontId >= 0 && font.valid()) {
		const int glyphHeight = font.lineHeight();
		const int lineAdvance = command.text.lineHeight > 0 ? command.text.lineHeight : glyphHeight;
		const int lineBoxOffset = command.text.lineHeight > 0 ? (lineAdvance - glyphHeight) / 2 : 0;
		gea::framework::graphics::Glyph space{};
		const int spaceAdvance = hangSpaces ? (font.glyph(' ', &space) ? space.advance : font.sizePx() / 2) : 0;
		drawVerticalLines(command, text, glyphHeight, spaceAdvance, [&font](int cp, int next) { return font.advance(cp, next); },
		                  [&font, &tile, lineBoxOffset](int cp, int pen, int right, int clipY0, int clipY1) {
			                  gea::framework::graphics::Glyph glyph{};
			                  if (!font.glyph(cp, &glyph) || glyph.width <= 0 || glyph.height <= 0) return;
			                  const int top = lineBoxOffset + font.ascender() - glyph.bearingY;
			                  blitTurnedGlyph(tile, right - top - glyph.height + 1, pen + glyph.bearingX, glyph.height, glyph.width, clipY0, clipY1,
			                                  [&font, &glyph](int row, int col) { return font.coverage(glyph, row, col); });
		                  });
		return;
	}
#endif
	// Scaled cells, at most a tile tall and wide; each cell row and column maps to
	// a source row and bit once per run, not per pixel.
	const float scale = command.text.scale < 0.1f ? 1.0f : command.text.scale;
	const int glyphWidth = std::clamp(static_cast<int>(kBitmapFontWidth * scale + 0.5f), 1, kTurnedGlyphTilePixels);
	const int glyphHeight = std::clamp(static_cast<int>(kBitmapFontHeight * scale + 0.5f), 1, kTurnedGlyphTilePixels);
	std::uint8_t sourceRow[kTurnedGlyphTilePixels], sourceBit[kTurnedGlyphTilePixels];
	for (int row = 0; row < glyphHeight; ++row) sourceRow[row] = static_cast<std::uint8_t>(row * kBitmapFontHeight / glyphHeight);
	for (int col = 0; col < glyphWidth; ++col) sourceBit[col] = static_cast<std::uint8_t>(0x80 >> (col * kBitmapFontWidth / glyphWidth));
	const auto &bitmap = gea::framework::graphics::FontRegistry::bitmap8x16();
	drawVerticalLines(command, text, glyphHeight, hangSpaces ? glyphWidth : 0, [glyphWidth](int, int) { return glyphWidth; },
	                  [&bitmap, &tile, &sourceRow, &sourceBit, glyphWidth, glyphHeight](int cp, int pen, int right, int clipY0, int clipY1) {
		                  const std::uint8_t *bits = bitmap.glyphRows(cp);
		                  const std::uint8_t *rows = sourceRow, *columns = sourceBit;
		                  blitTurnedGlyph(tile, right - glyphHeight + 1, pen, glyphHeight, glyphWidth, clipY0, clipY1,
		                                  [bits, rows, columns](int row, int col) -> std::uint8_t { return (bits[rows[row]] & columns[col]) ? 255 : 0; });
	                  });
}

}  // namespace
#endif

}  // namespace gea::embedded::ui
