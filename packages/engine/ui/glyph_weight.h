// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <algorithm>
#include <cmath>

namespace gea::embedded::ui {
// Synthetic weight for an antialiased glyph. Expand about the original
// centerline, retaining fractional coverage on both sides of each stem.
template<class Coverage>
float emboldenGlyph(int x, int y, int size, Coverage coverage)
{
	const float radius = size / 48.f;
	const int whole = int(radius);
	const float partial = radius - whole;
	float inside = 0;
	for (int i = x - whole; i <= x + whole; ++i)
		inside = std::max(inside, std::max(coverage(i, y), coverage(x, y + i - x)));
	const int step = whole + 1;
	const float outside = std::max({coverage(x - step, y), coverage(x + step, y),
	                                coverage(x, y - step), coverage(x, y + step)});
	return inside + partial * std::max(0.f, outside - inside);
}
}
