// SPDX-License-Identifier: Apache-2.0
#include "internal.h"
#include "image.h"

#include <image.h>
#include <algorithm>

namespace gea::embedded::ui {

namespace {

struct ImageFitRect {
	int x = 0;
	int y = 0;
	int width = 0;
	int height = 0;
};

class ImageFitResolver {
public:
	static ImageFitRect resolve(const Node &node, int imageWidth, int imageHeight)
	{
		const int contentWidth = node.layout.width - boxInsets(node.computedStyle(), true);
		const int contentHeight = node.layout.height - boxInsets(node.computedStyle(), false);
		ImageFitRect rect{
			node.layout.x + boxInset(node.computedStyle(), 3),
			node.layout.y + boxInset(node.computedStyle(), 0),
			contentWidth,
			contentHeight,
		};

		if (node.computedStyle().image_fit == 1 || node.computedStyle().image_fit == 4) {
			const int scaledWidth = (imageWidth * contentHeight) / imageHeight;
			const int scaledHeight = (imageHeight * contentWidth) / imageWidth;
			if (scaledWidth <= contentWidth) {
				rect.width = scaledWidth;
				rect.height = contentHeight;
			} else {
				rect.width = contentWidth;
				rect.height = scaledHeight;
			}
			if (node.computedStyle().image_fit == 4 && rect.width >= imageWidth && rect.height >= imageHeight) {
				rect.width = imageWidth;
				rect.height = imageHeight;
			}
			center(node, rect);
		} else if (node.computedStyle().image_fit == 2) {
			const int scaledWidth = (imageWidth * contentHeight) / imageHeight;
			const int scaledHeight = (imageHeight * contentWidth) / imageWidth;
			if (scaledWidth >= contentWidth) {
				rect.width = scaledWidth;
				rect.height = contentHeight;
			} else {
				rect.width = contentWidth;
				rect.height = scaledHeight;
			}
			center(node, rect);
		} else if (node.computedStyle().image_fit == 3) {
			rect.width = imageWidth;
			rect.height = imageHeight;
			center(node, rect);
		}

		return rect;
	}

private:
	static void center(const Node &node, ImageFitRect &rect)
	{
		rect.x = node.layout.x + boxInset(node.computedStyle(), 3) + (node.layout.width - boxInsets(node.computedStyle(), true) - rect.width) / 2;
		rect.y = node.layout.y + boxInset(node.computedStyle(), 0) + (node.layout.height - boxInsets(node.computedStyle(), false) - rect.height) / 2;
	}
};

bool hasImageRadius(const Node &node)
{
	return node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(0)] > 0 ||
	       node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(1)] > 0 ||
	       node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(2)] > 0 ||
	       node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(3)] > 0;
}

void setScaledBlitRadius(DisplayCommand *cmd, const Node &node)
{
	cmd->scaledBlit.tl = node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(0)];
	cmd->scaledBlit.tr = node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(1)];
	cmd->scaledBlit.br = node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(2)];
	cmd->scaledBlit.bl = node.computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(3)];
}

bool applyAxisAlignedTransform(const Node &node, ImageFitRect &rect)
{
	int16_t xs[4] = {};
	int16_t ys[4] = {};
	ViewRenderer::transformedRectCorners(node, false, rect.x, rect.y, rect.width, rect.height, xs, ys);
	if (xs[0] != xs[3] || xs[1] != xs[2] || ys[0] != ys[1] || ys[2] != ys[3]) return false;
	if (xs[1] < xs[0] || ys[2] < ys[0]) return false;

	rect.x = xs[0];
	rect.y = ys[0];
	rect.width = xs[1] - xs[0];
	rect.height = ys[2] - ys[0];
	return rect.width > 0 && rect.height > 0;
}

}  // namespace

void ImageRenderer::layout(int id, bool autoWidth, bool autoHeight)
{
	if (!GEA_UI_IMAGE_NODES) return;
	Node *n = &Tree::instance().nodes()[id];
	auto &images = gea::framework::graphics::ImageStore::instance();
	int iw = images.width(n->image_id);
	int ih = images.height(n->image_id);

	if (autoWidth && iw > 0) n->layout.width = iw + boxInsets(n->computedStyle(), true);
	if (autoHeight && ih > 0) n->layout.height = ih + boxInsets(n->computedStyle(), false);
	n->layout.width = clampBorderBoxSize(n->computedStyle(), n->layout.width, true);
	n->layout.height = clampBorderBoxSize(n->computedStyle(), n->layout.height, false);
}

double ImageRenderer::naturalRatio(const Node &node)
{
	if (!GEA_UI_IMAGE_NODES || node.image_id < 0) return 0;
	auto &images = gea::framework::graphics::ImageStore::instance();
	const int iw = images.width(node.image_id);
	const int ih = images.height(node.image_id);
	return iw > 0 && ih > 0 ? static_cast<double>(iw) / ih : 0;
}

int ImageRenderer::naturalSize(const Node &node, bool horizontal)
{
	if (!GEA_UI_IMAGE_NODES || node.image_id < 0) return 0;
	auto &images = gea::framework::graphics::ImageStore::instance();
	return std::max(0, horizontal ? images.width(node.image_id) : images.height(node.image_id));
}

void ImageRenderer::record(const Node &node)
{
	const Node *n = &node;
	if (n->type != NodeType::Image || n->image_id < 0) return;

	auto &images = gea::framework::graphics::ImageStore::instance();
	const gea::framework::graphics::pixel::native_t *pixels = images.currentPixels(n->image_id);
	if (!pixels) return;
	const uint8_t *alpha = images.currentAlpha(n->image_id);

	int iw = images.width(n->image_id);
	int ih = images.height(n->image_id);
	if (iw <= 0 || ih <= 0) return;

	ImageFitRect fit = ImageFitResolver::resolve(*n, iw, ih);
	if (!applyAxisAlignedTransform(*n, fit)) {
		DisplayCommand *cmd = DisplayList::instance().append();
		if (!cmd) return;
		DisplayList::instance().retainImage(n->image_id);
		cmd->type = DisplayCommandType::BlitImageProjected;
		auto &image = cmd->projectedBlit;
		image.pixels = pixels;
		image.alpha = alpha;
		image.sourceWidth = iw;
		image.sourceHeight = ih;
		image.x = fit.x;
		image.y = fit.y;
		image.width = fit.width;
		image.height = fit.height;
		image.tl = n->computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(0)];
		image.tr = n->computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(1)];
		image.br = n->computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(2)];
		image.bl = n->computedStyle().border_radius[GEA_CSS_RADIUS_INDEX(3)];
		image.backfaceHidden = n->computedStyle().backface_hidden;
		ViewRenderer::transformedRectCorners(*n, false, fit.x, fit.y, fit.width, fit.height, image.xs, image.ys);
		int x0 = image.xs[0], x1 = x0, y0 = image.ys[0], y1 = y0;
		for (int corner = 1; corner < 4; ++corner) {
			x0 = std::min(x0, int(image.xs[corner]));
			x1 = std::max(x1, int(image.xs[corner]));
			y0 = std::min(y0, int(image.ys[corner]));
			y1 = std::max(y1, int(image.ys[corner]));
		}
		cmd->bx = x0; cmd->by = y0; cmd->bw = x1 - x0; cmd->bh = y1 - y0;
		return;
	}

	// A magnified still is resampled once and kept (ImageStore::scaledPixels):
	// filtering it again on every frame cost a photo carousel ~30 ms per frame.
	// Rounded images keep their own scaled path.
	if ((iw != fit.width || ih != fit.height) && !hasImageRadius(*n) &&
	    images.scaledPixels(n->image_id, fit.width, fit.height, &pixels, &alpha)) {
		iw = fit.width;
		ih = fit.height;
	}

	if (iw == fit.width && ih == fit.height && !hasImageRadius(*n)) {
		DisplayCommand *cmd = DisplayList::instance().append();
		if (!cmd) return;
		DisplayList::instance().retainImage(n->image_id);
		cmd->type = DisplayCommandType::BlitImage;
		cmd->bx = fit.x; cmd->by = fit.y; cmd->bw = fit.width; cmd->bh = fit.height;
		cmd->blit.pixels = pixels;
		cmd->blit.alpha = alpha;
		cmd->blit.sourceWidth = iw;
		cmd->blit.sourceHeight = ih;
		cmd->blit.dx = fit.x;
		cmd->blit.dy = fit.y;
		cmd->blit.sourcePacked = 0;  // decoded images are unpacked (one value per byte)
		cmd->blit.boundsClip = 0;
		return;
	}

	DisplayCommand *cmd = DisplayList::instance().append();
	if (!cmd) return;
	DisplayList::instance().retainImage(n->image_id);
	cmd->type = DisplayCommandType::BlitImageScaled;
	cmd->bx = fit.x; cmd->by = fit.y; cmd->bw = fit.width; cmd->bh = fit.height;
	cmd->scaledBlit.pixels = pixels;
	cmd->scaledBlit.alpha = alpha;
	cmd->scaledBlit.sourceWidth = iw;
	cmd->scaledBlit.sourceHeight = ih;
	cmd->scaledBlit.dx = fit.x;
	cmd->scaledBlit.dy = fit.y;
	cmd->scaledBlit.dw = fit.width;
	cmd->scaledBlit.dh = fit.height;
	cmd->scaledBlit.boundsClip = 0;
	setScaledBlitRadius(cmd, *n);
}

}  // namespace gea::embedded::ui
