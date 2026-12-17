// Standalone display-list diff test. No display, filesystem or image host.
#include "display_present.h"
#include <cassert>

namespace gea::framework::graphics {
ImageStore &ImageStore::instance() { static ImageStore store; return store; }
void ImageStore::release(int id) { assert(id == -1); }
bool ImageStore::pixelsMayChange(const pixel::native_t *) const { return true; }
}

int main()
{
	using namespace gea::framework::display_present;
	using Type = gea::platform::display::DisplayPresentCommandType;
	Frame a, b;
	for (auto *frame : {&a, &b}) {
		auto &commands = frame->commands;
		commands.emplace_back().type = Type::Clear;
		if (frame == &b) {
			auto &marker = commands.emplace_back();
			marker.type = Type::FillRectRgb565;
			marker.x = 60; marker.y = 48; marker.w = 8; marker.h = 4;
		}
		for (int i = 0; i < 80; ++i) {
			auto &hud = commands.emplace_back();
			hud.type = Type::FillRectRgb565;
			hud.x = i*2; hud.y = 200; hud.w = 2; hud.h = 14;
		}
	}
	Rect damage[8];
	for (bool reverse : {true,false}) {
		assert(dirtyRects(reverse ? &a : &b, reverse ? b : a, damage, 8, 240, 240) == 1);
		assert(damage[0].x0 == 60 && damage[0].y0 == 48 && area(damage[0]) == 32);
	}
	// A repeated element must not consume any neighboring changes.
	b.commands[1].y = 204;
	assert(dirtyRects(&a, b, damage, 8, 240, 240) == 1 && area(damage[0]) == 32);
	b.commands.back().color = 7;
	assert(dirtyRects(&a, b, damage, 1, 240, 240) == 1 && damage[0].x1 == 159);
	assert(dirtyRects(&a, a, damage, 8, 240, 240) == 0);
	b.commands.front().color = 2;
	assert(dirtyRects(&a, b, damage, 8, 240, 240) == 1 && area(damage[0]) == 240*240);
	gea::framework::graphics::pixel::native_t pixels[4]{};
	for (auto *frame : {&a, &b}) {
		frame->commands.clear();
		frame->commands.emplace_back().type = Type::Clear;
		auto &image = frame->commands.emplace_back();
		image.type = Type::DrawImage;
		image.pixels = pixels;
		image.srcWidth = image.srcHeight = 2;
		image.x = image.y = 40;
	}
	auto &added = b.commands.emplace_back();
	added.type = Type::FillRectRgb565;
	added.x = 16; added.y = 16; added.w = added.h = 2;
	std::swap(b.commands[1], b.commands[2]);
	assert(dirtyRects(&a, b, damage, 8, 240, 240) == 2);
}
