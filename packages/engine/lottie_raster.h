#pragma once

// Draws one frame of a compiled Lottie program onto a Canvas, anti-aliased,
// with the engine's svg rasterizer (ui/svg_geometry.h). Implemented in
// lottie_raster.cpp.

#include "canvas.h"
#include "lottie_program.h"

namespace gea::framework::lottie {

// Draws `frame` with its composition origin at (x, y) and every composition
// unit scaled by `scale`. Respects the canvas clip and global alpha, blends
// source-over onto what is already there, and marks only what it touched dirty.
void drawFrame(graphics::Canvas &canvas, const Program &program, std::uint16_t frame, float x, float y, float scale);

}  // namespace gea::framework::lottie
