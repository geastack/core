// SPDX-License-Identifier: Apache-2.0
#pragma once

namespace gea::embedded::ui {

class RootScrollOnlyRefresh {
public:
	struct DirtyNode {
		int id;
		int x0;
		int y0;
		int x1;
		int y1;
		// A node outside the scroll subtree that overlaps the viewport (a
		// floating button): the blit drags its pixels by the scroll distance, so
		// it is repainted at its own box and at the box shifted by the scroll.
		bool overlay = false;
	};

	static int refresh(int root, int width, int height);
#if GEA_EMBEDDED_VIRTUAL_LIST_BAND_FLUSH
	struct Band { int first, last, right, left = 0; };
	static int changedBands(int node, int width, int height, Band (&bands)[4]);
#endif

private:
	static int refreshNode(int root,
	                       DirtyNode *extraDirtyNodes,
	                       int *extraDirtyCount,
	                       int *slotNodes,
	                       int *slotCount,
	                       int width,
	                       int height);
	static void shiftDescendantLayoutY(int id, int dy);
	static void shiftDescendantLayoutX(int id, int dx);
};

}  // namespace gea::embedded::ui
