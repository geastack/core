// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <memory>
#include <algorithm>
#include <cmath>
#include <type_traits>

#include "canvas.h"
#include "canvas_paint.h"
#include <image.h>
#include <display.h>
#include "node.h"

#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

namespace gea::framework::display_present { struct Frame; }

namespace gea::embedded::ui {

// Borrow numeric containers for the duration of one draw call. Typed arrays
// need no temporary vectors; only the retained triangle command owns a copy.
class CanvasNumericArrayView {
public:
	template <typename Container>
	CanvasNumericArrayView(const Container &values)
	    : source_(&values), size_(values.size()),
	      read_(+[](const void *source, std::size_t index, bool truncate) {
		      const auto &container = *static_cast<const Container *>(source);
		      using Element = std::remove_cvref_t<decltype(container[index])>;
		      static_assert(std::is_arithmetic_v<Element>,
		                    "Canvas arrays must contain numeric values");
		      if constexpr (std::is_floating_point_v<Element>) {
			      const auto value = container[index];
			      if (!std::isfinite(value))
				      return std::int64_t{0};
			      if constexpr (std::is_same_v<Element, float>) {
				      // Keep ordinary Float32 coordinates on the hardware float path.
				      if (value >= -2147483648.0f && value < 2147483520.0f)
					      return static_cast<std::int64_t>(static_cast<std::int32_t>(
					          truncate ? std::trunc(value) : std::round(value)));
			      }
			      return static_cast<std::int64_t>(
			          std::clamp(truncate ? std::trunc(static_cast<double>(value))
			                              : std::round(static_cast<double>(value)),
			                     -2147483648.0, 4294967295.0));
		      } else {
			      return static_cast<std::int64_t>(container[index]);
		      }
	      }) {}

	std::size_t size() const { return size_; }

	std::int64_t operator[](std::size_t index) const { return read_(source_, index, false); }

	// Integer order and packed RGBA values retain integer conversion semantics.
	std::int64_t truncated(std::size_t index) const { return read_(source_, index, true); }

private:
	const void *source_;
	std::size_t size_;
	std::int64_t (*read_)(const void *, std::size_t, bool);
};

struct CanvasPerfStats {
	std::int64_t canvasLookupUs = 0;
	std::int64_t markDirtyUs = 0;
	std::int64_t clearRectUs = 0;
	std::int64_t fillRectUs = 0;
	std::int64_t fillCircleUs = 0;
	std::int64_t fillTriangleUs = 0;
	std::int64_t drawImageUs = 0;
	std::int64_t fillTextUs = 0;
	std::int64_t batchFlushUs = 0;
	int canvasLookupCalls = 0;
	int markDirtyCalls = 0;
	int clearRectCalls = 0;
	int fillRectCalls = 0;
	int fillCircleCalls = 0;
	int fillTriangleCalls = 0;
	int drawImageCalls = 0;
	int fillTextCalls = 0;
	int batchBeginCalls = 0;
	int batchEndCalls = 0;
	int batchFlushCalls = 0;
};

enum class CanvasPresentCommandType : std::uint8_t {
	Clear,
	FillRectRgb565,
	StrokeRectRgb565,
	FillTriangleRgb565,
	FillCircleRgb565,
	StrokeCircleRgb565,
	FillCirclesRgb565,
	DrawImage,
	DrawImageScaled,
	DrawImageRotated90CW,
	DrawImageTiledX,
	FillText,
	FillTrianglesRgb565,
	PaintRows
};

struct CanvasPresentCommand {
	std::vector<gea::platform::display::DisplayVerticalRun> extraStrokes;
	gea::framework::graphics::ImageReference imageReference;
	CanvasPresentCommandType type = CanvasPresentCommandType::Clear;
	gea::framework::graphics::pixel::native_t clearColor = 0;
	gea::framework::graphics::pixel::native_t color = 0;
	const gea::framework::graphics::pixel::native_t *pixels = nullptr;
	const std::uint8_t *alphaPixels = nullptr;
	int srcWidth = 0;
	int srcHeight = 0;
	int x = 0;
	int y = 0;
	int w = 0;
	int h = 0;
	int x0 = 0;
	int y0 = 0;
	int x1 = 0;
	int y1 = 0;
	int x2 = 0;
	int y2 = 0;
	int radius = 0;
	float scale = 1.0f;
	// Baked-font routing for FillText: a valid family id draws via the
	// rasterized Inter atlases; -1 falls back to the scaled bitmap font.
	int fontFamilyId = -1;
	int fontSizePx = 16;
	std::uint8_t alpha = 255;
	// DrawImageScaled: the image mixed with `color` at tint/255 (0: none).
	std::uint8_t tint = 0;
	bool pixelDouble = false;
	bool bilinearBlocks = false;
	std::string text;
	std::vector<std::uint16_t> xs;
	std::vector<std::uint16_t> ys;
	std::vector<gea::framework::graphics::pixel::native_t> colors;
	// FillTrianglesRgb565: entries pre-packed in painter's (depth) order.
	std::vector<gea::framework::graphics::TriangleEntry> triangles;
	// PaintRows: held until the batch ends.
	std::shared_ptr<const gea::platform::display::DisplayRowPaint> painter;
};

void canvasPerfStatsReset();
CanvasPerfStats canvasPerfStatsRead();
void canvasTotalsRead(int *begin, int *end, int *fillRect, int *drawImage, int *nullPixels, int *presentOk);

// Everything a 2D context carries between calls: the open batch and its
// recorded commands, styles, the current path. One per canvas, shared by every
// CanvasRenderingContext2D for it -- `getContext('2d')` hands back the same
// object each time, so a context passed to a helper (a by-value copy in
// generated code) must draw into, and style, the same batch as the original.
struct CanvasMatrix {
 double a,b,c,d,e,f;
 double m11=a,m12=b,m21=c,m22=d,m41=e,m42=f;
 bool is2D=true;
 bool isIdentity=a==1 && b==0 && c==0 && d==1 && e==0 && f==0;
};
struct CanvasAttributes {
 bool alpha = GEA_PIXEL_FORMAT_IS_8888, desynchronized=false, willReadFrequently=false;
 std::string colorSpace="srgb",colorType="unorm8";
};
struct CanvasTextMetrics {
	double actualBoundingBoxAscent=0;
	double actualBoundingBoxDescent=0;
	double actualBoundingBoxLeft=0;
	double actualBoundingBoxRight=0;
	double alphabeticBaseline=0;
	double fontBoundingBoxAscent=0;
	double fontBoundingBoxDescent=0;
	double hangingBaseline=0;
	double ideographicBaseline=0;

	double width = 0.0;
};

struct CanvasSavedState {
	CanvasPaint paint;
	gea::framework::graphics::pixel::native_t fillStyle_ = gea::framework::graphics::pixel::nativeColor(0, 0, 0);
	gea::framework::graphics::pixel::native_t strokeStyle_ = gea::framework::graphics::pixel::nativeColor(0, 0, 0);
	std::string fillStyleSource_;
	std::string strokeStyleSource_;
	bool fillStyleCached_ = false;
	bool strokeStyleCached_ = false;
	double lineWidth_ = 1.0;
	std::vector<double> lineDash_;
	double lineDashOffset_ = 0.0;
	float fontScale_ = 10.0f / 16;
	int fontFamilyId_ = -1;
	int fontSizePx_ = 10;
	std::string lastFontStr_;
	std::uint8_t globalAlpha_ = 255;
	std::uint8_t fillAlpha_ = 255;
	std::uint8_t strokeAlpha_ = 255;
	double transform_[6] = {1.0, 0.0, 0.0, 1.0, 0.0, 0.0};
	bool hasTransform_ = false;
	int clipDepth_ = 0;
};

struct CanvasContextState {
	CanvasPaint paint;
	std::uint32_t identity_ = 0;
	std::shared_ptr<gea::framework::display_present::Frame> retainedFrame_;
	std::shared_ptr<gea::framework::display_present::Frame> pendingRetainedFrame_;
	int retainedWidth_ = 0;
	int retainedHeight_ = 0;
	int retainedDamageX0_ = 0, retainedDamageY0_ = 0;
	int retainedDamageX1_ = -1, retainedDamageY1_ = -1;
	bool retainedBatchChanged_ = false;
	gea::framework::graphics::Canvas *batchCanvas_ = nullptr;
	std::vector<CanvasPresentCommand> presentCommands_;
	std::size_t presentCommandCount_ = 0;
	gea::framework::graphics::pixel::native_t fillStyle_ = gea::framework::graphics::pixel::nativeColor(0, 0, 0);
	gea::framework::graphics::pixel::native_t strokeStyle_ = gea::framework::graphics::pixel::nativeColor(0, 0, 0);
	std::string fillStyleSource_;
	std::string strokeStyleSource_;
	Path2D path;
	double lineWidth_ = 1.0;
	std::vector<double> lineDash_;
	double lineDashOffset_ = 0.0;
	double transform_[6] = {1.0, 0.0, 0.0, 1.0, 0.0, 0.0};
	bool hasTransform_ = false;
	std::vector<CanvasSavedState> stateStack_;
	float fontScale_ = 10.0f / 16;
	int fontFamilyId_ = -1;
	int fontSizePx_ = 10;
	// Cache the last CSS font string so setFont can skip the parse + FontRegistry
	// lookups when an app re-sets the same font every frame (e.g. an FPS readout).
	std::string lastFontStr_;
	std::uint8_t globalAlpha_ = 255;
	std::uint8_t fillAlpha_ = 255;
	std::uint8_t strokeAlpha_ = 255;
	// drawImageData under way at a globalAlpha below 1: the image mixed with
	// imageTintColor_ (the fillStyle) at imageTint_/255 (0: none).
	std::uint8_t imageTint_ = 0;
	bool pixelDouble_ = false;
	bool bilinearBlocks_ = false;
	gea::framework::graphics::pixel::native_t imageTintColor_ = 0;
	int batchDepth_ = 0;
	bool fillStyleCached_ = false;
	bool strokeStyleCached_ = false;
	bool presentRecording_ = false;
	bool batchDirty_ = false;
};

class CanvasRenderingContext2D {
public:
	// A non-explicit default ctor is required so this type can be a by-value
	// field of a geatsc-generated anonymous-record struct: those structs are
	// aggregates that the generated code value-initializes with `Record{}`,
	// which copy-`{}`-initializes each field — and copy-init cannot select an
	// `explicit` constructor. `explicit` is kept on the int form so a bare
	// `int` still can't implicitly convert to a context.
	CanvasRenderingContext2D() : nodeId_(-1), state_(stateFor(-1)) {}
	explicit CanvasRenderingContext2D(int nodeId) : nodeId_(nodeId), state_(stateFor(nodeId)) {}
	// The shared state of canvas `nodeId`; -1 is the direct-canvas display.
	static std::shared_ptr<CanvasContextState> stateFor(int nodeId);
	// Drops canvas `nodeId`'s state, so a node id reused later starts clean.
	static void releaseState(int nodeId);
	static void releaseAllStates();
	static void materializeRetainedCanvas(int nodeId);
	static bool replayRetainedCanvas(int nodeId, std::uint32_t identity, int x, int y, int width, int height);
	static bool hasRetainedCanvas(int nodeId);
	static bool retainedCanvasDamage(int nodeId, int &x0, int &y0, int &x1, int &y1);
	static void clearRetainedCanvasDamage();

	bool valid() const { return nodeId_ >= 0; }
	// The absence state `valid()` already answers, in the spelling a test uses.
	// A default-constructed context refers to no canvas (`nodeId_ == -1`) and
	// `getContext('2d')` on a node that is not a canvas hands one back, so
	// `if (!ctx) return` is the guard an app writes -- and every other gea
	// handle answers it this way (`gea::NativeHandle`, the Apple bridge's
	// wrappers, `gea::host::GeaEmbeddedImage`). Explicit, so it never
	// participates in arithmetic or overload resolution.
	explicit operator bool() const { return valid(); }
	void setFillStyle(const std::string &value);
	void setFillStyleRgb565(gea::framework::graphics::pixel::native_t color);
	void setStrokeStyle(const std::string &value);
	void setStrokeStyleRgb565(gea::framework::graphics::pixel::native_t color);
	void setGlobalAlpha(double alpha);
	void setLineWidth(double width);
	std::string direction() const { return state_->paint.direction; }
	void setDirection(const std::string & v) { if (v == "inherit" || v == "ltr" || v == "rtl") state_->paint.direction = v; }
	std::string lang() const { return state_->paint.lang; }
	void setLang(const std::string & v) { state_->paint.lang = v; }
	std::string fontStretch() const { return state_->paint.fontStretch; }
	void setFontStretch(const std::string & v) { if (v == "normal" || v == "ultra-condensed" || v == "extra-condensed" || v == "condensed" || v == "semi-condensed" || v == "semi-expanded" || v == "expanded" || v == "extra-expanded" || v == "ultra-expanded") state_->paint.fontStretch = v; }
	std::string fontKerning() const { return state_->paint.fontKerning; }
	void setFontKerning(const std::string & v) { if (v == "auto" || v == "normal" || v == "none") state_->paint.fontKerning = v; }
	std::string fontVariantCaps() const { return state_->paint.fontVariantCaps; }
	void setFontVariantCaps(const std::string & v) { if (v == "normal" || v == "small-caps" || v == "all-small-caps" || v == "petite-caps" || v == "all-petite-caps" || v == "unicase" || v == "titling-caps") state_->paint.fontVariantCaps = v; }
	std::string textRendering() const { return state_->paint.textRendering; }
	void setTextRendering(const std::string & v) { if (v == "auto" || v == "optimizeSpeed" || v == "optimizeLegibility" || v == "geometricPrecision") state_->paint.textRendering = v; }
	double letterSpacingPixels() const { return state_->paint.letterPx; }
	std::string letterSpacing() const { return state_->paint.letterSpacing; }
	void setLetterSpacing(const std::string & v);
	std::string wordSpacing() const { return state_->paint.wordSpacing; }
	void setWordSpacing(const std::string & v);
	bool imageSmoothingEnabled() const { return state_->paint.imageSmoothingEnabled; }
	void setImageSmoothingEnabled(bool v) { state_->paint.imageSmoothingEnabled = v; }
	std::string imageSmoothingQuality() const { return state_->paint.imageSmoothingQuality; }
	void setImageSmoothingQuality(const std::string & v) { if (v == "low" || v == "medium" || v == "high") state_->paint.imageSmoothingQuality = v; }
	std::string filter() const { return state_->paint.filter; }
	void setFilter(const std::string & v);

	void reset();
	void drawFocusIfNeeded(NodeHandle element);
	void drawFocusIfNeeded(const Path2D &path,NodeHandle element);
	void drawElementImage(NodeHandle element,double dx,double dy);
	void drawElementImage(NodeHandle element,double dx,double dy,double dw,double dh);
	void drawElementImage(NodeHandle element,double sx,double sy,double sw,double sh,double dx,double dy);
	void drawElementImage(NodeHandle element,double sx,double sy,double sw,double sh,double dx,double dy,double dw,double dh);
	template<class Options> requires (!std::is_arithmetic_v<Options>)
	void drawElementImage(NodeHandle el,double dx,double dy,const Options&) { drawElementImage(el,dx,dy); }
	template<class Options> requires (!std::is_arithmetic_v<Options>)
	void drawElementImage(NodeHandle el,double dx,double dy,double dw,double dh,const Options&) { drawElementImage(el,dx,dy,dw,dh); }
	template<class Options> requires (!std::is_arithmetic_v<Options>)
	void drawElementImage(NodeHandle el,double sx,double sy,double sw,double sh,double dx,double dy,const Options&) { drawElementImage(el,sx,sy,sw,sh,dx,dy); }
	template<class Options> requires (!std::is_arithmetic_v<Options>)
	void drawElementImage(NodeHandle el,double sx,double sy,double sw,double sh,double dx,double dy,double dw,double dh,const Options&) { drawElementImage(el,sx,sy,sw,sh,dx,dy,dw,dh); }
	CanvasMatrix getTransform() const {
		auto m=state_->transform_;
		return {m[0],m[1],m[2],m[3],m[4],m[5]};
	}
	NodeHandle canvasElement() const { return NodeHandle(nodeId_); }
	CanvasAttributes getContextAttributes() const { return {}; }
	bool isContextLost() const { return !state_; }
	bool isPointInPath(double x,double y,const std::string &rule="nonzero");
	bool isPointInPath(const Path2D &path,double x,double y,const std::string &rule="nonzero");
	bool isPointInStroke(double x,double y);
	bool isPointInStroke(const Path2D &path,double x,double y);
	void fillText(const std::string &text,double x,double y,double maxWidth);
	void strokeText(const std::string &text,double x,double y,double maxWidth=1e30);
	std::string font() const { return state_->lastFontStr_.empty() ? "10px sans-serif" : state_->lastFontStr_; }
	std::string fillStyle() const;
	std::string strokeStyle() const;
	void setFont(const std::string &font);
	std::string textBaseline() const { return state_->paint.baseline; }
	std::string textAlign() const { return state_->paint.align; }
	const std::vector<double> &getLineDash() const { return state_->lineDash_; }
	void setTextBaseline(const std::string &v)
	{
		if (v == "top" || v == "bottom" || v == "middle" || v == "alphabetic" || v == "hanging" || v == "ideographic")
			state_->paint.baseline = v;
	}
	void setTextAlign(const std::string &v)
	{
		if (v == "start" || v == "end" || v == "left" || v == "right" || v == "center")
			state_->paint.align = v;
	}
	void clear();
	void clearRect(int x, int y, int w, int h);
	void clearRect(double x, double y, double w, double h);
	void fillRect(int x, int y, int w, int h);
	void fillRect(double x, double y, double w, double h);
	void strokeRect(int x, int y, int w, int h);
	void strokeRect(double x, double y, double w, double h);
	void fillCircle(int x, int y, int radius);
	void fillCircle(double x, double y, double radius);
	void strokeCircle(int x, int y, int radius);
	void strokeCircle(double x, double y, double radius);
	void fillCircleRgb565(int x, int y, int radius, gea::framework::graphics::pixel::native_t color);
	void fillCircleRgb565(double x, double y, double radius, gea::framework::graphics::pixel::native_t color);
	void fillTriangleRgb565(int x0, int y0, int x1, int y1, int x2, int y2, gea::framework::graphics::pixel::native_t color);
	void fillTriangleRgb565(double x0, double y0, double x1, double y1, double x2, double y2, gea::framework::graphics::pixel::native_t color);
	void fillCirclesRgb565(const std::vector<std::int32_t> &xs,
	                       const std::vector<std::int32_t> &ys,
	                       int radius,
	                       const std::vector<gea::framework::graphics::pixel::native_t> &colors);
	// count>=0 batches only the first `count` triples (lets callers reuse a fixed-size
	// scratch array without a per-frame slice/copy); count<0 uses the full array length.
	// Pointer + count overloads. Callers whose coordinates live in a typed array
	// (the standard batching idiom: fixed-size scratch Uint16Array reused every
	// frame with a smaller live `count`) bound to the std::vector overloads only
	// through gea_cpp_typed_array's implicit operator std::vector<Element>(),
	// which heap-allocates and copies the FULL array per call and ignores
	// `count`. Measured on bubble-grid: ~150us per call independent of how many
	// circles it carried, ~2.3ms/frame across 15 calls. These take the elements
	// where they already are.
	void fillCirclesRgb565(const std::uint16_t *xs,
	                       const std::uint16_t *ys,
	                       int radius,
	                       const gea::framework::graphics::pixel::native_t *colors,
	                       int count);
	void fillCirclesRgb565(const std::uint16_t *xs,
	                       const std::uint16_t *ys,
	                       int radius,
	                       const gea::framework::graphics::pixel::NativeColor *colors,
	                       int count);
	void fillCirclesRgb565(const std::vector<std::uint16_t> &xs,
	                       const std::vector<std::uint16_t> &ys,
	                       int radius,
	                       const std::vector<gea::framework::graphics::pixel::native_t> &colors,
	                       int count = -1);
	void fillCirclesRgb565(const std::vector<std::uint16_t> &xs,
	                       const std::vector<std::uint16_t> &ys,
	                       int radius,
	                       const std::vector<gea::framework::graphics::pixel::NativeColor> &colors,
	                       int count = -1);
	void fillCirclesRgb565(const std::vector<std::int32_t> &xs,
	                       const std::vector<std::int32_t> &ys,
	                       int radius,
	                       gea::framework::graphics::pixel::native_t color);
	void fillCirclesRgb565(const std::vector<std::uint16_t> &xs,
	                       const std::vector<std::uint16_t> &ys,
	                       int radius,
	                       gea::framework::graphics::pixel::native_t color);
	// Batched triangles, one recorded command per call: `order[0..count)` gives
	// the paint (depth) order into the coordinate/colour arrays. colors hold
	// 0xRRGGBBAA app values (converted to native pixels during packing). This
	// replaces per-triangle fillTriangleRgb565 calls whose per-command record +
	// replay dispatch dominated at a few hundred triangles per frame.
	void fillTrianglesRgb565Sorted(const CanvasNumericArrayView &x0s,
	                               const CanvasNumericArrayView &y0s,
	                               const CanvasNumericArrayView &x1s,
	                               const CanvasNumericArrayView &y1s,
	                               const CanvasNumericArrayView &x2s,
	                               const CanvasNumericArrayView &y2s,
	                               const CanvasNumericArrayView &colors,
	                               const CanvasNumericArrayView &order,
	                               int count);
	void beginPath() { state_->path.data->clear(); }
	void arc(double x, double y, double r, double start, double end, bool ccw = false) { currentPath().arc(x, y, r, start, end, ccw); }
	void ellipse(double x, double y, double rx, double ry, double rotation, double start, double end, bool ccw = false) { currentPath().ellipse(x, y, rx, ry, rotation, start, end, ccw); }
	void arcTo(double x1, double y1, double x2, double y2, double r) { currentPath().arcTo(x1, y1, x2, y2, r); }
	void bezierCurveTo(double x1, double y1, double x2, double y2, double x, double y) { currentPath().bezierCurveTo(x1, y1, x2, y2, x, y); }
	void quadraticCurveTo(double x1, double y1, double x, double y) { currentPath().quadraticCurveTo(x1, y1, x, y); }
	void moveTo(double x, double y) { currentPath().moveTo(x, y); }
	void lineTo(double x, double y) { currentPath().lineTo(x, y); }
	void rect(double x, double y, double w, double h) { currentPath().rect(x, y, w, h); }
	void closePath() { currentPath().closePath(); }
	template<class R = double> void roundRect(double x,double y,double w,double h,const R &r=0.) { currentPath().roundRect(x,y,w,h,r); }
	void fill(const std::string &rule="nonzero") { paintPath(*state_->path.data,false,rule=="evenodd"); }
	void stroke() { paintPath(*state_->path.data,true,false); }
	void clip(const std::string &rule="nonzero");
	void fill(const Path2D &p,const std::string &rule="nonzero") { paintPath(transformed(p),false,rule=="evenodd"); }
	void stroke(const Path2D &p) { paintPath(transformed(p),true,false); }
	void clip(const Path2D &p,const std::string &rule="nonzero");
	CanvasGradient createLinearGradient(double x,double y,double u,double v) { return CanvasGradient::linear(x,y,u,v); }
	CanvasGradient createRadialGradient(double x,double y,double r,double u,double v,double s) { return CanvasGradient::radial(x,y,r,u,v,s); }
	CanvasGradient createConicGradient(double angle,double x,double y) { return CanvasGradient::conic(angle,x,y); }
	CanvasPattern createPattern(int imageId,const std::string &repeat);
	CanvasPattern createPattern(NodeHandle source,const std::string &repeat);
	void setFillStyle(const CanvasPattern &p){if(p.tile)setFillStyle(CanvasGradient(p));}
	void setStrokeStyle(const CanvasPattern &p){if(p.tile)setStrokeStyle(CanvasGradient(p));}
	void setFillStyle(const CanvasGradient &g) { state_->paint.fill=g; }
	void setStrokeStyle(const CanvasGradient &g) { state_->paint.stroke=g; }
	void setGlobalCompositeOperation(const std::string &s);
	std::string globalCompositeOperation() const { return canvas2d::names[int(state_->paint.op)]; }
	std::string shadowColor() const { return state_->paint.shadowName; }
	double shadowOffsetX() const { return state_->paint.offsetX; }
	double shadowOffsetY() const { return state_->paint.offsetY; }
	double shadowBlur() const { return state_->paint.blur; }
	double lineWidth() const { return state_->lineWidth_; }
	double lineDashOffset() const { return state_->lineDashOffset_; }
	double miterLimit() const { return state_->paint.pen.miterLimit; }
	double globalAlpha() const { return state_->paint.globalAlpha; }
	std::string lineCap() const {
		const auto v=state_->paint.pen.cap;
		return v==svg::LineCap::Round?"round":v==svg::LineCap::Square?"square":"butt";
	}
	std::string lineJoin() const {
		const auto v=state_->paint.pen.join;
		return v==svg::LineJoin::Round?"round":v==svg::LineJoin::Bevel?"bevel":"miter";
	}
	void setShadowColor(const std::string &s);
	void setShadowBlur(double x) { if(std::isfinite(x) && x>=0)state_->paint.blur=x; }
	void setShadowOffsetX(double x) { if(std::isfinite(x))state_->paint.offsetX=x; }
	void setShadowOffsetY(double x) { if(std::isfinite(x))state_->paint.offsetY=x; }
	void setLineCap(const std::string &s);
	void setLineJoin(const std::string &s);
	void setMiterLimit(double x) { if(std::isfinite(x) && x>0)state_->paint.pen.miterLimit=float(x); }
	void readImageData(int x,int y,int w,int h,std::uint8_t *rgba);
	void setTransform() { resetTransform(); }
	void setTransform(const CanvasMatrix &m) {setTransform(m.a,m.b,m.c,m.d,m.e,m.f);}
	template<class Ref> void setTransform(const Ref &m) {
		const auto t = Path2D::readTransform(m);
		setTransform(t.a,t.b,t.c,t.d,t.e,t.f);
	}
	void save();
	void restore();
	void setTransform(double a, double b, double c, double d, double e, double f);
	void resetTransform();
	void transform(double a, double b, double c, double d, double e, double f);
	void scale(double sx, double sy);
	void translate(double tx, double ty);
	void rotate(double radians);
	void setLineDash(const std::vector<double> &segments);
	template <typename ArrayRef>
	  requires requires(const ArrayRef &a) { a->size(); (*a)[0]; }
	void setLineDash(const ArrayRef &segments)
	{
		std::vector<double> vals;
		if (segments) {
			vals.reserve(segments->size());
			for (std::size_t i = 0; i < segments->size(); ++i) vals.push_back(static_cast<double>((*segments)[i]));
		}
		setLineDash(vals);
	}
	void setLineDashOffset(double offset);
	void fillText(const std::string &text, int x, int y);
	void fillText(const std::string &text, double x, double y);
	void drawImage(int imageId, int dx, int dy);
	void drawImage(NodeHandle sourceCanvas, int dx, int dy);
	void drawImage(NodeHandle sourceCanvas, double dx, double dy);
	void drawImage(NodeHandle sourceCanvas, int dx, int dy, int dw, int dh);
	void drawImage(NodeHandle sourceCanvas, double dx, double dy, double dw, double dh);
	void drawImage(NodeHandle sourceCanvas, double sx, double sy, double sw, double sh, double dx, double dy, double dw, double dh);
	// drawImage at full opacity whatever globalAlpha is: putImageData.
	void putImage(int imageId, int dx, int dy);
	// putImage scaled into (dx, dy, dw, dh): drawImageData.
	void putImage(int imageId, int dx, int dy, int dw, int dh, bool bilinearBlocks = false);
	// Draws `height` rows of `width` opaque pixels, row r read from
	// `pixels + r * stride`, at (dx, dy). The rows must stay valid until the
	// frame is presented: they are recorded, not copied. This is a sub-rectangle
	// of a larger buffer -- putImageData's dirty rectangle -- without a copy.
	// Like putImageData, it ignores globalAlpha.
	void drawPixelRows(const gea::framework::graphics::pixel::native_t *pixels, int stride, int width, int height, int dx, int dy);
	void drawImage(int imageId, double sx, double sy, double sw, double sh, double dx, double dy, double dw, double dh);
	// Repaints the whole canvas, a strip of rows at a time, with `painter`. In a
	// batch the display runs it as the frame is sent, straight into its transfer
	// buffers; what the batch draws afterwards lands on top.
	// `changed` holds `count` numbers, pairs of a first row and the row after the
	// last, that name what differs from the last drawRows; null: anything may.
	void drawRows(gea::platform::display::DisplayRowPainter painter, const std::int32_t *changed = nullptr, std::size_t count = 0);
	void putPixels(const gea::framework::graphics::pixel::native_t *pixels, int width, int height, int dx, int dy,
				   int rx, int ry, int rw, int rh);
	void drawImage(int imageId, double dx, double dy);
	void drawImage(int imageId, int dx, int dy, int dw, int dh);
	void drawImage(int imageId, double dx, double dy, double dw, double dh);
	void drawImageRotated90CW(int imageId, int dx, int dy, int dw, int dh);
	void drawImageRotated90CW(int imageId, double dx, double dy, double dw, double dh);
	// Draw an image masked to a circle inscribed in the destination box. Lets an
	// OPAQUE sprite (a JPEG, which has no alpha channel) render as a round tile
	// without carrying an alpha plane: the blit simply skips the pixels outside
	// the shape. Square opaque tiles would otherwise paint their corners over
	// whatever they overlap.
	// Advance width in the current font, independent of the alignment anchor.
	CanvasTextMetrics measureText(const std::string &text);
	// Offset from fillText's y anchor to the vertical centre of the text's ink.
	double measureTextInkCenter(const std::string &text);
	void drawImageCircle(int imageId, int dx, int dy, int dw, int dh);
	void drawImageCircle(int imageId, double dx, double dy, double dw, double dh);
	void drawImageTiledX(int imageId, int dx, int dy, int width);
	void drawImageTiledX(int imageId, double dx, double dy, double width);
	// Clips the draws that follow to the rectangle, inside any clip already
	// pushed, until popClip; flush() pops what is left. A clipped draw never
	// counts as the display's backdrop (see drawImage).
	void pushClip(int x, int y, int w, int h);
	void popClip();
	// A canvas repainted only under clips: its outermost clips since the last
	// call are its exact damage, up to kClipDamageBoxes (the dirty-region
	// limit; more merge into the last). False, with no boxes, when it drew
	// without a clip or pushed none;
	// the tree then uses the bitmap's dirty box. Always consumes.
	static constexpr int kClipDamageBoxes = 32;
	static bool takeClipDamage(int nodeId, int boxes[][4], int *count);
	// A second copy of the canvas's pixels (allocated on first use, one canvas
	// at a time): store copies a rectangle into it, restore copies it back
	// and counts as a draw. Both keep to the current clip.
	void storeBackground(int x, int y, int w, int h);
	void restoreBackground(int x, int y, int w, int h);
	// Frees a canvas node's background copy (the node is going away).
	static void releaseBackground(int nodeId);
	void flush();
	void beginBatch();
	void endBatch();

private:
	Path2D &currentPath();
	svg::Path transformed(const Path2D &p);
	void paintPath(const svg::Path &p,bool stroke,bool evenOdd,const CanvasBitmap *bitmap=nullptr,bool deviceBitmap=false);
	svg::Path strokeOutline(const svg::Path &path);
	void drawTextMask(const std::string &text,double x,double y,double maxWidth,bool stroke);
	void paintBitmap(const CanvasBitmap &bitmap,bool deviceBitmap=false);
	double textAdvance(const std::string &text, int size, double density) const;

	gea::framework::graphics::Canvas *canvas();
	gea::framework::graphics::Canvas *drawingCanvas();
	bool recordingPresentBatch() const;
	void prepareBitmapOnlyDraw();
	static void paintRowsOn(gea::framework::graphics::Canvas &surface, const gea::platform::display::DisplayRowPainter &painter);
	bool retainNumericBatch();
	std::vector<gea::platform::display::DisplayPresentCommand> displayPresentCommands(bool compact = false) const;
	void appendPresentClear(gea::framework::graphics::pixel::native_t color);
	void appendPresentFillRect(int x, int y, int w, int h, gea::framework::graphics::pixel::native_t color);
	void appendPresentStrokeRect(int x, int y, int w, int h, gea::framework::graphics::pixel::native_t color);
	void appendPresentFillTriangle(int x0,
	                               int y0,
	                               int x1,
	                               int y1,
	                               int x2,
	                               int y2,
	                               gea::framework::graphics::pixel::native_t color);
	void appendPresentFillCircle(int x, int y, int radius, gea::framework::graphics::pixel::native_t color);
	void appendPresentStrokeCircle(int x, int y, int radius, gea::framework::graphics::pixel::native_t color);
	void appendPresentCircles(const std::uint16_t *xs,
	                          const std::uint16_t *ys,
	                          int radius,
	                          const gea::framework::graphics::pixel::native_t *colors,
	                          int count);
	void appendPresentCircles(const std::uint16_t *xs,
	                          const std::uint16_t *ys,
	                          int radius,
	                          const gea::framework::graphics::pixel::NativeColor *colors,
	                          int count);
	void appendPresentCircles(const std::vector<std::uint16_t> &xs,
	                          const std::vector<std::uint16_t> &ys,
	                          int radius,
	                          const std::vector<gea::framework::graphics::pixel::native_t> &colors,
	                          int count = -1);
	void appendPresentCircles(const std::vector<std::uint16_t> &xs,
	                          const std::vector<std::uint16_t> &ys,
	                          int radius,
	                          const std::vector<gea::framework::graphics::pixel::NativeColor> &colors,
	                          int count = -1);
	void appendPresentCirclesUniform(const std::vector<std::uint16_t> &xs,
	                                 const std::vector<std::uint16_t> &ys,
	                                 int radius,
	                                 gea::framework::graphics::pixel::native_t color);
	void appendPresentTriangles(const CanvasNumericArrayView &x0s,
	                            const CanvasNumericArrayView &y0s,
	                            const CanvasNumericArrayView &x1s,
	                            const CanvasNumericArrayView &y1s,
	                            const CanvasNumericArrayView &x2s,
	                            const CanvasNumericArrayView &y2s,
	                            const CanvasNumericArrayView &colors,
	                            const CanvasNumericArrayView &order,
	                            int count);
	void appendPresentDrawImage(const gea::framework::graphics::pixel::native_t *pixels,
	                            const std::uint8_t *alphaPixels,
	                            int srcWidth,
	                            int srcHeight,
	                            int x,
	                            int y, int imageId = -1);
	void appendPresentDrawImageScaled(int imageId, const gea::framework::graphics::pixel::native_t *pixels,
	                                  const std::uint8_t *alphaPixels,
	                                  int srcWidth,
	                                  int srcHeight,
	                                  int x,
	                                  int y,
	                                  int w,
	                                  int h,
	                                  int radius = 0);
	void appendPresentDrawImageRotated90CW(const gea::framework::graphics::pixel::native_t *pixels,
	                                       const std::uint8_t *alphaPixels,
	                                       int srcWidth,
	                                       int srcHeight,
	                                       int x,
	                                       int y,
	                                       int w,
	                                       int h);
		void appendPresentDrawImageTiledX(const gea::framework::graphics::pixel::native_t *pixels,
		                                  const std::uint8_t *alphaPixels,
		                                  int srcWidth,
		                                  int srcHeight,
		                                  int x,
		                                  int y,
		                                  int w);
		void appendPresentFillText(const std::string &text, int x, int y, gea::framework::graphics::pixel::native_t color);
		CanvasPresentCommand &appendPresentCommand(CanvasPresentCommandType type);
		void resetPresentCommands();
		void replayPresentBatchToCanvas(gea::framework::graphics::Canvas &surface);
		bool presentBatch();
		void applyDrawState(gea::framework::graphics::Canvas &surface) const;
	// Element-tree canvases: fillRect/clearRect and drawImage under a rotation,
	// skew or mirroring (the axis-aligned fast paths take the rest).
	void fillTransformedRect(double x, double y, double w, double h, gea::framework::graphics::pixel::native_t color);
	void drawImageTransformed(int imageId, double dx, double dy, double dw, double dh, bool circle = false);
	void drawCanvasTransformed(NodeHandle sourceCanvas, double sx, double sy, double sw, double sh,
	                           double dx, double dy, double dw, double dh);
	void markDirty();
	void markDrawDirty();

		int nodeId_;
		std::shared_ptr<CanvasContextState> state_;
};

class CanvasElement : public NodeHandle {
public:
	using NodeHandle::NodeHandle;
	static CanvasElement create();
	CanvasRenderingContext2D getContext2D() const;
};

}  // namespace gea::embedded::ui
