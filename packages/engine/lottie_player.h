#pragma once

// Animation sampling and playback. SVG owns all geometry and painting.

#include <memory>
#include "canvas.h"
#include "lottie_program.h"

namespace gea::framework::lottie {

// Owned by one player. The frame task prepares the pose before display workers
// read it. Direct callers and legacy assets can also draw without a cache.
struct PreparedFrame;
using FrameCache = std::shared_ptr<PreparedFrame>;
// When supplied, damage covers changes since the previous prepared pose.
// Without a previous pose (or on allocation failure) the caller must also
// invalidate its last displayed bounds.
struct FrameDamage {
	Box box{};
	bool incremental = false;
};
Box prepareFrame(FrameCache &cache, const Program &program, float frame, FrameDamage *damage = nullptr);

// Draws `frame` with its composition origin at (x, y) and every composition
// unit scaled by `scale`. Respects the canvas clip and global alpha, blends
// source-over onto what is already there, and marks only what it touched dirty.
void drawFrame(graphics::Canvas &canvas, const Program &program, float frame, float x, float y, float scale,
               const PreparedFrame *prepared = nullptr);

}  // namespace gea::framework::lottie
