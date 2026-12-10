#pragma once

#include <cstdint>

#ifndef GEA_EMBEDDED_TTF_FREETYPE
#define GEA_EMBEDDED_TTF_FREETYPE 0
#endif

namespace gea::framework::graphics {

struct Glyph {
	int codepoint = 0;
	int sourceX = 0;
	int sourceY = 0;
	int width = 0;
	int height = 0;
	int advance = 0;
	int bearingX = 0;
	int bearingY = 0;
	int advance16 = -1;
};

class Font {
public:
	virtual ~Font() = default;

	virtual bool valid() const = 0;
	virtual int sizePx() const = 0;
	virtual int lineHeight() const = 0;
	virtual int ascender() const = 0;
	virtual bool glyph(int codepoint, Glyph *out) const = 0;
	virtual std::uint8_t coverage(const Glyph &glyph, int row, int col) const = 0;
	virtual int advance(int codepoint, int nextCodepoint = 0) const
	{
		(void)nextCodepoint;
		Glyph value{};
		return glyph(codepoint, &value) ? value.advance : sizePx() / 2;
	}
};

class BitmapFont : public Font {
public:
	static constexpr int kFirstCodepoint = 0x20;
	static constexpr int kLastCodepoint = 0x7e;
	static constexpr int kGlyphCount = kLastCodepoint - kFirstCodepoint + 1;
	static constexpr int kWidth = 8;
	static constexpr int kHeight = 16;

	bool valid() const final;
	int sizePx() const final;
	int lineHeight() const final;
	int ascender() const final;
	bool glyph(int codepoint, Glyph *out) const final;
	std::uint8_t coverage(const Glyph &glyph, int row, int col) const final;

	// Takes a CODEPOINT, not a byte. Typed `char` this silently truncated every
	// non-ASCII glyph: a caller decoding UTF-8 properly still narrowed U+2014 to
	// one byte, and a caller not decoding at all handed over three bytes in turn
	// and got three substitution glyphs. `rowsForCodepoint` already substitutes
	// out-of-range codepoints, which is the whole of the fallback policy.
	const std::uint8_t *glyphRows(int codepoint) const;

protected:
	virtual const std::uint8_t *rowsForCodepoint(int codepoint) const = 0;
};

class BitmapFont8x16 final : public BitmapFont {
public:
	static const BitmapFont8x16 &instance();

private:
	const std::uint8_t *rowsForCodepoint(int codepoint) const final;

	static const std::uint8_t glyphs[kGlyphCount][kHeight];
};

struct FontKerningPair
{
	int left = 0;
	int right = 0;
	int adjustment16 = 0;
};

// Baked glyph record, 8 bytes (a Glyph is 36). The generator emits this form
// for every font whose values fit and keeps the wide Glyph form for the rest,
// so nothing is ever refused:
//   offsetAdvance: bits 0..19 = byte offset of the glyph's bitmap in the flat
//                  atlas (fonts up to 1 MB), bits 20..31 = advance in 1/16 px
//                  (advances up to 255 px).
//   width/height:  glyph box, 0..255 px.  bearingX/Y: -128..127 px.
// The bitmap is the glyph's own tight box at 4 bits per pixel, rows padded to
// whole bytes, left pixel in the high nibble.
struct PackedGlyph {
	std::uint32_t offsetAdvance = 0;
	std::uint8_t width = 0;
	std::uint8_t height = 0;
	std::int8_t bearingX = 0;
	std::int8_t bearingY = 0;
};

// A run of consecutive codepoints whose packed glyphs are consecutive too:
// codepoint first + i is glyph index + i. Codepoints are not stored per glyph.
struct PackedGlyphRange {
	std::uint32_t first = 0;
	std::uint16_t count = 0;
	std::uint16_t index = 0;
};

struct RasterizedFontData {
	int id = 0;
	int sizePx = 0;
	int lineHeight = 0;
	int ascender = 0;
	int descender = 0;
	int glyphCount = 0;
	const Glyph *glyphs = nullptr;
	int atlasWidth = 0;
	int atlasHeight = 0;
	const std::uint8_t *atlas = nullptr;
	// Bits per atlas pixel. 8 = one coverage byte per pixel (the default, and
	// what runtime-rasterized fonts always produce). 2 = four pixels per byte,
	// baked offline for panels that can only show four gray levels; rows are
	// byte-aligned (stride = (atlasWidth + 3) / 4) and the leftmost pixel of a
	// byte sits in the most significant bit pair.
	int atlasBits = 8;
	int kerningCount = 0;
	const FontKerningPair *kerning = nullptr;
	bool strictGlyphLookup = false;
	int fallbackCodepoint = -1;
#if GEA_EMBEDDED_TTF_FREETYPE
 // Runtime slot reuse must not reuse Canvas sprite/glyph-cache identity.
 std::uint64_t generation = 0;
#else
 static constexpr std::uint64_t generation = 0;
#endif
	// Packed form (generator-baked fonts). When packedGlyphs is set, `glyphs`
	// is unused, glyphCount counts packed glyphs, `atlas` is the flat 4-bit
	// bitmap stream described on PackedGlyph, and atlasBits is 4.
	const PackedGlyph *packedGlyphs = nullptr;
	const PackedGlyphRange *packedRanges = nullptr;
	int packedRangeCount = 0;
	// Class-based kerning over packed glyph indices: a pair's adjustment is
	// kernValues[leftClass[l] * kernRightClasses + rightClass[r]] in 1/16 px,
	// scaled by 2^kernShift (chosen per font so every value fits a byte). A
	// font with more than 255 classes on a side keeps the wide pair table.
	const std::uint8_t *kernLeftClass = nullptr;
	const std::uint8_t *kernRightClass = nullptr;
	const std::int8_t *kernValues = nullptr;
	int kernRightClasses = 0;
	int kernShift = 0;
};

class RasterizedFont final : public Font {
public:
	RasterizedFont() = default;
	explicit RasterizedFont(const RasterizedFontData *data);

	bool valid() const final;
	int sizePx() const final;
	int lineHeight() const final;
	int ascender() const final;
	bool glyph(int codepoint, Glyph *out) const final;
	std::uint8_t coverage(const Glyph &glyph, int row, int col) const final;
	int advance(int codepoint, int nextCodepoint = 0) const final;
	const RasterizedFontData *data() const { return data_; }

private:
	const RasterizedFontData *data_ = nullptr;
};

// The font drawn for text that names no font family (Ioskeley Mono NL
// SemiCondensed). Layout still measures that text in 8x16 cells: one
// cell per codepoint, half the font size wide and the font size tall. This
// class only draws a glyph into such a cell, at the size where its capitals
// and baseline sit where the 8x16 font put them (rows 2..11, baseline at
// row 12), so switching fonts moves no text and changes no measured size.
class DefaultFont {
public:
	// 8-bit coverage, `cellWidth` x `cellHeight`, row-major, for `codepoint`
	// drawn into one cell. Codepoints the font lacks draw as '?', like the
	// 8x16 font. The rows stay valid while the Cell lives; null means draw
	// nothing (out of memory).
	class Cell {
	public:
		Cell(int codepoint, int cellWidth, int cellHeight);
		~Cell();
		Cell(const Cell &) = delete;
		Cell &operator=(const Cell &) = delete;

		const std::uint8_t *rows() const { return rows_; }

	private:
		const std::uint8_t *rows_ = nullptr;
		int slot_ = -1;
	};
};

struct RuntimeFontProvider {
	int (*lookupFamily)(const char *family);
	const char *(*familyName)(int familyId);
	const std::uint8_t *(*fontBytes)(int familyId, unsigned long *length);
};

class FontRegistry {
public:
	static RasterizedFont rasterized(int fontId);
	static RasterizedFont rasterizedFamily(int familyId, int sizePx);
	static RasterizedFont rasterizedFamily(int familyId, int sizePx, int weight, int stretch);
	static const BitmapFont8x16 &bitmap8x16();
	static void invalidateRuntimeFonts();
	static void setRuntimeFontProvider(const RuntimeFontProvider *provider);
	static int familyId(const char *family);
	static const char *familyName(int familyId);
};

namespace generated {

const RasterizedFontData *lookupFont(int fontId);
const RasterizedFontData *lookupFontForFamily(int familyId, int sizePx);
int lookupFontFamily(const char *family);
const char *lookupFontFamilyName(int familyId);
const std::uint8_t *lookupRuntimeTtfFontForFamily(int familyId, unsigned long *length);
// Codepoints beyond printable ASCII that runtime TTF slots must cover: the
// generator's raster baseline plus every `--gea-font-charset` the app declares.
const int *runtimeTtfDeclaredCodepoints(int *count);
void ensureLinked();

}  // namespace generated

}  // namespace gea::framework::graphics
