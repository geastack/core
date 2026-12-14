// SPDX-License-Identifier: Apache-2.0
#include "internal.h"

#include "pixel.h"
#include "tree_state.h"
#include "svg_element.h"
#include "control_commit.h"
#include "input_retirement.h"

#include "services/frame_scheduler.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// Applications with short canvases can tune native momentum without replacing
// the engine gesture/scroll path. Defaults retain the existing long-list feel.
#ifndef GEA_SCROLL_MOMENTUM_LAUNCH_BOOST
#define GEA_SCROLL_MOMENTUM_LAUNCH_BOOST 1.45f
#endif
#ifndef GEA_SCROLL_MOMENTUM_CARRY_BOOST
#define GEA_SCROLL_MOMENTUM_CARRY_BOOST 2.0f
#endif
#ifndef GEA_SCROLL_MOMENTUM_MAX_VELOCITY
#define GEA_SCROLL_MOMENTUM_MAX_VELOCITY 24.0f
#endif
#ifndef GEA_SCROLL_MOMENTUM_MIN_VELOCITY
#define GEA_SCROLL_MOMENTUM_MIN_VELOCITY 0.2f
#endif
#ifndef GEA_SCROLL_MOMENTUM_DECAY_MS
#define GEA_SCROLL_MOMENTUM_DECAY_MS 680.0f
#endif
#ifndef GEA_SCROLL_MOMENTUM_STOP_VELOCITY
#define GEA_SCROLL_MOMENTUM_STOP_VELOCITY 0.012f
#endif

namespace gea::embedded::ui {

namespace {

// Scroll-pacing trace (GEA_SCROLL_TRACE=1): logs gesture brackets, every
// applied drag delta, fling launches, and each momentum tick on the shared
// monotonic-ms timebase so uneven per-frame scroll jumps can be correlated
// with touch-event arrival ([sc.ev]) and frame pacing ([sc.fr]).
// A compile-time define as well as the environment variable: an embedded target
// has no environment, so getenv() left this trace -- and the hit-routing audit
// below it -- unreachable on exactly the devices whose input routing is hardest
// to observe from the outside.
#ifndef GEA_SCROLL_TRACE
#define GEA_SCROLL_TRACE 0
#endif

bool scrollTraceEnabled()
{
#if GEA_SCROLL_TRACE
	return true;
#else
	static const bool enabled = [] {
		const char *v = std::getenv("GEA_SCROLL_TRACE");
		return v && *v && *v != '0';
	}();
	return enabled;
#endif
}

class InputController {
	enum class ScrollAxis : std::int8_t {
		None = 0,
		X,
		Y
	};

public:
	static InputController &instance()
	{
		static InputController controller;
		return controller;
	}

	// Where every pointer walk starts: the mounted root, which is what is on
	// screen. Node 0 is only the first node created, and an element an app
	// creates before it mounts (a detached probe, an Image) takes it, leaving
	// the root at a later id: walking from 0 then hits that detached node and
	// nothing the user sees.
	static int inputRoot(const Tree &tree)
	{
		const int root = tree.mountedRoot();
		return root >= 0 && root < tree.nodeCount() ? root : 0;
	}

	int hitTest(int x, int y)
	{
		Tree &tree = Tree::instance();
		if (tree.nodeCount() == 0) return -1;
		const int nodeId = hitTestNodeId(inputRoot(tree), x, y);
		return pressTargetForNode(nodeId);
	}

	int hitTestNode(int x, int y)
	{
		Tree &tree = Tree::instance();
		if (tree.nodeCount() == 0) return -1;
		return hitTestNodeId(inputRoot(tree), x, y);
	}

	void pointerDown(int x, int y)
	{
		Tree &tree = Tree::instance();
		clearActiveTouch();
		// A new finger touch pauses any in-flight momentum scroll. Stash
		// the current velocity so that if the user flicks again in the same
		// direction, the new fling can add to it — iOS-style "re-flick to
		// accelerate". If the next gesture turns out to be just a tap, we
		// drop the carry-over in startMomentum().
		carryOverVelocity_ = momentumVelocity_;
		carryOverAxis_ = momentumAxis_;
		cancelMomentum();
		pointerDownMs_ = gea::framework::services::FrameScheduler::nowMs();
		activeScrollNode_ = tree.nodeCount() == 0 ? -1 : findScrollNodeId(inputRoot(tree), x, y);
		activeScrollOwner_=NodeHandle(activeScrollNode_);
		snapAccumDy_ = 0;
		downX_ = x;
		downY_ = y;
		activeScrollAxis_ = ScrollAxis::None;
		scrollLastX_ = x;
		scrollLastY_ = y;
		resetVelocitySamples();
		pushVelocitySample(x, y);
		if (scrollTraceEnabled())
			std::fprintf(stderr, "[sc.down] t=%d x=%d y=%d node=%d carry=%.3f\n",
			             gea::framework::services::FrameScheduler::nowMs(), x, y, activeScrollNode_,
			             carryOverVelocity_);

		if (tree.nodeCount() == 0) {
			return;
		}

		const int nodeId = hitTestNodeId(inputRoot(tree), x, y);
		if (nodeId < 0) {
			return;
		}
		// A `touch-action="none"` element (e.g. a horizontal drag slider) owns the
		// gesture: don't let an ancestor scroll container steal it.
		if (activeScrollNode_ >= 0 && nodeChainDisablesScroll(nodeId)) {
			activeScrollNode_ = -1;activeScrollOwner_={};
		}
		// Hit-routing audit (camera-studio tap-misrouting investigation): the
		// resolved node, its tag, and its layout box for every pointer down.
		// Behind the same switch as every other trace in this file -- it went out
		// ungated and wrote to stderr on every pointer down in every app, which
		// is a per-tap stdio call on the frame task and, on a target where
		// stderr is not usable, a crash in the input path rather than a log line.
		if (scrollTraceEnabled()) {
			Node &hit = tree.nodes()[nodeId];
			std::fprintf(stderr, "[hit.down] (%d,%d) -> node=%d tag=%s rect=(%d,%d %dx%d)\n", x, y, nodeId,
			             tree.tagName(nodeId) ? tree.tagName(nodeId) : "?", hit.layout.x, hit.layout.y,
			             hit.layout.width, hit.layout.height);
		}

		const int activeNodeId = findActiveTouchNodeId(nodeId);
		if (activeNodeId < 0) {
			return;
		}

		Node &node = tree.nodes()[activeNodeId];
		activeTouchNode_ = activeNodeId;activeTouchOwner_=NodeHandle(activeNodeId);
		savedBackgroundColor_ = node.computedStyle().bg_color;
		savedHasBackground_ = node.computedStyle().has_bg;
		node.mutableStyle().bg_color = node.mutableStyle().has_active_bg ? node.mutableStyle().active_bg_color : lightenNativeColor(node.mutableStyle().bg_color);
		node.mutableStyle().has_bg = 1;
		activeBackgroundColor_ = node.computedStyle().bg_color;
		activeHasBackground_ = node.computedStyle().has_bg;
		node.render.dirty = 1;  // paint-only: press highlight recolors in place
#if GEA_CSS_SCROLLING
		node.render.non_scroll_dirty = 1;
#endif
		// We mutated bg_color directly (bypassing setStyleValue), so the
		// direct-replay refresh path would otherwise keep the cached
		// pre-press color in the display list. Mark commands dirty so the
		// new pressed color actually renders.
		tree.markNodeDisplayCommandsDirty(activeNodeId);
	}

	int pointerMove(int x, int y)
	{
		Tree &tree = Tree::instance();
		if (!activeScrollOwner_.valid() || activeScrollOwner_.id()!=activeScrollNode_) {
			scrollLastX_ = x;
			scrollLastY_ = y;
			return 0;
		}

		const Node &innerNode = tree.nodes()[activeScrollNode_];
		const int dx = x - scrollLastX_;
		const int dy = y - scrollLastY_;
		scrollLastX_ = x;
		scrollLastY_ = y;
		// Sample the finger on every move — even when scroll hits a boundary
		// the finger is still moving and that velocity should drive the
		// eventual fling once the user moves back inside the range.
		pushVelocitySample(x, y);
		if (dx == 0 && dy == 0) return 0;

		if (activeScrollAxis_ == ScrollAxis::None) {
			// Decide the axis from the whole movement since the finger landed,
			// once it has moved far enough to tell (LVGL's scroll limit), and
			// hand the gesture to the scroller that can actually take it: the
			// innermost one, or the nearest ancestor when the inner one cannot
			// scroll that way (a vertical page inside a horizontal pager), or is
			// already at its end in the drag's direction (LVGL's scroll chain).
			const int tx = x - downX_;
			const int ty = y - downY_;
			if (std::abs(tx) <= kAxisSlopPx && std::abs(ty) <= kAxisSlopPx) return 0;
			const ScrollAxis want = std::abs(tx) > std::abs(ty) ? ScrollAxis::X : ScrollAxis::Y;
			const int sign = want == ScrollAxis::X ? (tx > 0 ? 1 : -1) : (ty > 0 ? 1 : -1);
			int chosen = -1;
			ScrollAxis chosenAxis = ScrollAxis::None;
			int fallback = -1;
			for (int current = activeScrollNode_; current >= 0 && current < tree.nodeCount();
			     current = tree.node(current).parent) {
				const Node &candidate = tree.node(current);
				if (!nodeCanScrollAxis(current, candidate, want)) continue;
				if (fallback < 0) fallback = current;
				if (canScrollToward(current, candidate, want, sign)) {
					chosen = current;
					chosenAxis = want;
					break;
				}
			}
			if (chosen < 0 && fallback >= 0) {
				chosen = fallback;
				chosenAxis = want;
			}
			if (chosen < 0) {
				// Nothing scrolls along the drag: the inner scroller takes the
				// other axis if it has one, as before.
				const ScrollAxis other = want == ScrollAxis::X ? ScrollAxis::Y : ScrollAxis::X;
				if (nodeCanScrollAxis(activeScrollNode_, innerNode, other)) {
					chosen = activeScrollNode_;
					chosenAxis = other;
				}
			}
			if (chosen < 0) return 0;
			if (chosen != activeScrollNode_) {
				activeScrollNode_ = chosen;
				activeScrollOwner_ = NodeHandle(chosen);
			}
			activeScrollAxis_ = chosenAxis;
			if (snapNode_ == chosen) cancelSnap();
			gestureStartScroll_ = chosenAxis == ScrollAxis::X ? scrollLeft(chosen) : scrollTop(chosen);
		}
		Node &node = tree.nodes()[activeScrollNode_];
		const bool canScrollX = nodeCanScrollX(activeScrollNode_, node);
		const bool canScrollY = nodeCanScrollY(activeScrollNode_, node);

		bool changed = false;
		if (dx != 0 && canScrollX && activeScrollAxis_ == ScrollAxis::X) {
			int next = scrollLeft(activeScrollNode_) - dx;
			const int maxX = scrollMaxX(activeScrollNode_, node);
			if (next < 0) next = 0;
			if (next > maxX) next = maxX;
			if (next != scrollLeft(activeScrollNode_)) {
				clearActiveTouch();
				setScrollLeft(activeScrollNode_, next);
				changed = true;
				if (scrollTraceEnabled())
					std::fprintf(stderr, "[sc.mv] t=%d x=%d dx=%d sx=%d\n",
					             gea::framework::services::FrameScheduler::nowMs(), x, dx, next);
			}
		}
		if (dy != 0 && canScrollY && activeScrollAxis_ == ScrollAxis::Y) {
			// Row-snap container (snap-step attr): hold the panel still while the
			// finger moves — pointerUp applies ONE quantized scroll, which lands as
			// a single isolated (quality-waveform) refresh on e-paper instead of a
			// refresh per touch-move.
			if (nodeSnapStepY(activeScrollNode_) > 0) {
				snapAccumDy_ += dy;
				if (std::abs(snapAccumDy_) > 8) clearActiveTouch();
				return 1;
			}
			int next = scrollTop(activeScrollNode_) - dy;
			const int maxY = scrollMaxY(activeScrollNode_, node);
			if (next < 0) next = 0;
			if (next > maxY) next = maxY;
			if (next != scrollTop(activeScrollNode_)) {
				clearActiveTouch();
				setScrollTop(activeScrollNode_, next);
				changed = true;
				if (scrollTraceEnabled())
					std::fprintf(stderr, "[sc.mv] t=%d y=%d dy=%d sy=%d\n",
					             gea::framework::services::FrameScheduler::nowMs(), y, dy, next);
			}
		}
		// A drag into a clamped edge still belongs to the scroll container.
		// Ignore small perpendicular jitter when the requested axis is absent.
		const int travel = activeScrollAxis_ == ScrollAxis::X ? x - downX_ : y - downY_;
		return changed || std::abs(travel) > kAxisSlopPx;
	}

	int pointerUp()
	{
		const int scrollNode = activeScrollOwner_.valid()?activeScrollNode_:-1;
		const ScrollAxis scrollAxis = activeScrollAxis_;
		activeScrollNode_ = -1;activeScrollOwner_={};
		activeScrollAxis_ = ScrollAxis::None;
		if (scrollTraceEnabled())
			std::fprintf(stderr, "[sc.up] t=%d node=%d\n",
			             gea::framework::services::FrameScheduler::nowMs(), scrollNode);

		const int snapStep = scrollNode >= 0 ? nodeSnapStepY(scrollNode) : 0;
		if (snapStep > 0 && scrollAxis == ScrollAxis::Y) {
			// Commit the held drag as one row-aligned scroll (no momentum).
			const int accum = snapAccumDy_;
			snapAccumDy_ = 0;
			Tree &tree = Tree::instance();
			Node &node = tree.node(scrollNode);
			const int cur = scrollTop(scrollNode);
			const int maxY = scrollMaxY(scrollNode, node);
			int raw = cur - accum;
			if (raw < 0) raw = 0;
			if (raw > maxY) raw = maxY;
			int snapped = ((raw + snapStep / 2) / snapStep) * snapStep;
			// An intentional drag always advances at least one row, even when the
			// quantizer would round back to the current offset.
			if (snapped == cur && std::abs(accum) >= 48)
				snapped = cur + (accum < 0 ? snapStep : -snapStep);
			if (snapped < 0) snapped = 0;
			if (snapped > maxY) snapped = maxY;
			if (snapped != cur) setScrollTop(scrollNode, snapped);
			resetVelocitySamples();
			if (activeTouchNode_ >= 0) clearActiveTouch();
			return -1;
		}
		snapAccumDy_ = 0;
		if (scrollNode >= 0 && scrollAxis != ScrollAxis::None && nodeSnapsToPages(scrollNode)) {
			pushVelocitySample(scrollLastX_, scrollLastY_);
			settleOnPage(scrollNode, scrollAxis);
			resetVelocitySamples();
			if (activeTouchNode_ >= 0) clearActiveTouch();
			return -1;
		}
		if (scrollNode >= 0 && nodeHasMomentumOptIn(scrollNode)) {
			pushVelocitySample(scrollLastX_, scrollLastY_);
			startMomentum(scrollNode, scrollAxis);
		}
		resetVelocitySamples();

		if (activeTouchNode_ >= 0) {
			clearActiveTouch();
		}
		return -1;
	}

	// Programmatic vertical scroll for non-pointer input — e.g. hardware
	// Up/Down buttons on touchless boards. Finds the first vertically
	// scrollable container in tree order and nudges it by `dy` layout pixels
	// (positive = toward the end of the content, i.e. "scroll down"), clamped
	// to the scroll range. Returns true if the offset actually changed. This
	// reuses the same scroll primitives as the touch path so VirtualList and
	// overflow:auto views behave identically.
	bool scrollFirstContainerY(int dy)
	{
		if (dy == 0) return false;
		const int id = firstContainerY();
		if (id < 0) return false;
		Node &node = Tree::instance().nodes()[id];
		const int cur = scrollTop(id);
		int next = cur + dy;
		const int maxY = scrollMaxY(id, node);
		if (next < 0) next = 0;
		if (next > maxY) next = maxY;
		if (next == cur) return false;
		setScrollTop(id, next);
		return true;
	}

	bool firstContainerYMetrics(int *top, int *maxY)
	{
		const int id = firstContainerY();
		if (id < 0) return false;
		if (top) *top = scrollTop(id);
		if (maxY) *maxY = scrollMaxY(id, Tree::instance().nodes()[id]);
		return true;
	}

	static int firstContainerY()
	{
		Tree &tree = Tree::instance();
		const int count = tree.nodeCount();
		for (int id = 0; id < count; ++id) {
			Node &node = tree.nodes()[id];
			if (isStructuralNodeType(node.type) || node.computedStyle().display == 1) continue;
			if (nodeCanScrollY(id, node)) return id;
		}
		return -1;
	}

	// Drop every piece of per-touch / per-fling state that points into the
	// previous tree's nodes. Called by Tree::clear() on app switch so the
	// next app's first frame doesn't get a momentum tick targeted at a
	// stale node id, an activeScrollNode that points to nothing valid, or
	// velocity samples from a touch the new app never saw.
	void reset()
	{
		treeState().hoveredNodeId = -1;
		activeTouchNode_ = -1;activeTouchOwner_={};hoveredOwner_={};
		savedBackgroundColor_ = 0;
		savedHasBackground_ = 0;
		activeBackgroundColor_ = 0;
		activeHasBackground_ = 0;
		activeScrollNode_ = -1;activeScrollOwner_={};
		activeScrollAxis_ = ScrollAxis::None;
		snapAccumDy_ = 0;
		scrollLastX_ = 0;
		scrollLastY_ = 0;
		resetVelocitySamples();
		cancelSnap();
		cancelMomentum();
		carryOverVelocity_ = 0.0f;
		carryOverAxis_ = ScrollAxis::None;
	}

	void cancelActiveGesture()
	{
		clearActiveTouch();
		activeScrollNode_=-1;activeScrollOwner_={};activeScrollAxis_=ScrollAxis::None;snapAccumDy_=0;
		resetVelocitySamples();carryOverVelocity_=0;carryOverAxis_=ScrollAxis::None;
	}
	void retireSubtrees(const InputRetirementRoots &removed,const InputRetirementRoots &retained)
	{
		auto leaving=[&](const NodeHandle &owner){return inputOwnerLeaving(owner,removed,retained);};
		if(leaving(activeTouchOwner_) || leaving(activeScrollOwner_)) cancelActiveGesture();
		if(leaving(momentumOwner_)) cancelMomentum();
		if(leaving(snapOwner_)) cancelSnap();
		if(leaving(hoveredOwner_)){treeState().hoveredNodeId=-1;hoveredOwner_={};StyleSheet::instance().hoverChanged();}
	}

	void setHoveredOwner(int node){hoveredOwner_=NodeHandle(node);}
	int hoveredId()const{return hoveredOwner_.valid()&&hoveredOwner_.id()==treeState().hoveredNodeId?hoveredOwner_.id():-1;}

	void tick(int timestampMs)
	{
		if (snapNode_ >= 0) tickSnap(timestampMs);
		if (momentumNode_ < 0) return;
		Tree &tree = Tree::instance();
		if (!momentumOwner_.valid() || momentumOwner_.id()!=momentumNode_) {
			cancelMomentum();
			return;
		}

		Node &node = tree.nodes()[momentumNode_];
		if (momentumAxis_ == ScrollAxis::None || !nodeCanScrollAxis(momentumNode_, node, momentumAxis_)) {
			cancelMomentum();
			return;
		}

		int dt = timestampMs - momentumLastTickMs_;
		if (dt <= 0) return;
		if (dt > 100) dt = 100;  // clamp huge dt (paused tab, GC, etc.)
		momentumLastTickMs_ = timestampMs;

		// scroll -= velocity * dt   (matches pointerMove convention:
		// finger moving right/down → delta > 0 → scroll decreases → content follows finger).
		momentumScrollAccum_ -= momentumVelocity_ * static_cast<float>(dt);

		int wholePixels = static_cast<int>(momentumScrollAccum_);
		momentumScrollAccum_ -= static_cast<float>(wholePixels);

		if (wholePixels != 0) {
			int next = momentumAxis_ == ScrollAxis::X ? scrollLeft(momentumNode_) + wholePixels
			                                          : scrollTop(momentumNode_) + wholePixels;
			const int maxScroll = momentumAxis_ == ScrollAxis::X ? scrollMaxX(momentumNode_, node)
			                                                     : scrollMaxY(momentumNode_, node);
			bool clamped = false;
			if (next < 0) {
				next = 0;
				clamped = true;
			} else if (next > maxScroll) {
				next = maxScroll;
				clamped = true;
			}
			if (momentumAxis_ == ScrollAxis::X)
				setScrollLeft(momentumNode_, next);
			else
				setScrollTop(momentumNode_, next);
			// A <virtual-list>'s recycled slots stay in sync on the scroll-only
			// fast path: RootScrollOnlyRefresh reconciles repositioned slot
			// children natively (no layout pass) and replays their old/new
			// rects, so momentum ticks no longer force the full-relayout path.
			// (That forced `non_scroll_dirty` halved the frame rate during
			// flings — 33-50ms full repaints — which read as scroll judder.)
			if (scrollTraceEnabled())
				std::fprintf(stderr, "[sc.fl] t=%d dt=%d v=%.3f px=%d s=%d%s\n",
				             timestampMs, dt, momentumVelocity_, wholePixels, next,
				             clamped ? " clamp" : "");
			if (clamped) {
				// Hit a boundary — kill the fling. (Could rubber-band here later.)
				cancelMomentum();
				return;
			}
		} else if (scrollTraceEnabled()) {
			std::fprintf(stderr, "[sc.fl] t=%d dt=%d v=%.3f px=0\n", timestampMs, dt, momentumVelocity_);
		}

		// Exponential decay. Keep the time constant closer to iOS-style
		// inertial scrolling: repeated flicks should build speed, and a long
		// list should coast instead of stopping under heavy friction.
		const float decay = std::exp(-static_cast<float>(dt) / kMomentumDecayMs);
		momentumVelocity_ *= decay;

		// Stop once velocity falls below a visible sub-pixel coast.
		if (std::fabs(momentumVelocity_) < kStopVelocity) {
			if (scrollTraceEnabled())
				std::fprintf(stderr, "[sc.stop] t=%d\n", timestampMs);
			cancelMomentum();
		}
	}

	// Page snapping (the `snap-page` attribute): a scroller whose pages are its
	// own width (horizontal) or height (vertical) -- LVGL's tabview content,
	// which scrolls one page per swipe and settles on a page edge.
	bool nodeSnapsToPages(int nodeId) const
	{
		Tree &tree = Tree::instance();
		if (nodeId < 0 || nodeId >= tree.nodeCount()) return false;
		return tree.hasAttribute(nodeId, "snap-page");
	}

	// Animate a scroller to `target` along `axis` with LVGL's scroll animation:
	// an ease-out over 200-400 ms, at 400 px/s between those bounds.
	void startSnap(int nodeId, ScrollAxis axis, int target)
	{
		Tree &tree = Tree::instance();
		if (nodeId < 0 || nodeId >= tree.nodeCount() || axis == ScrollAxis::None) return;
		const int from = axis == ScrollAxis::X ? scrollLeft(nodeId) : scrollTop(nodeId);
		cancelSnap();
		if (from == target) {
			dispatchScrollSettled(nodeId);
			return;
		}
		int duration = std::abs(target - from) * 1000 / kSnapSpeedPxPerS;
		if (duration < kSnapMinMs) duration = kSnapMinMs;
		if (duration > kSnapMaxMs) duration = kSnapMaxMs;
		snapNode_ = nodeId;
		snapOwner_ = NodeHandle(nodeId);
		snapAxis_ = axis;
		snapFrom_ = from;
		snapTo_ = target;
		snapStartMs_ = gea::framework::services::FrameScheduler::nowMs();
		snapDurationMs_ = duration;
		treeState().inputTickRequired = true;
	}

	void cancelSnap()
	{
		snapNode_ = -1;
		snapOwner_ = {};
		snapAxis_ = ScrollAxis::None;
		treeState().inputTickRequired = momentumNode_ >= 0;
	}

	void tickSnap(int timestampMs)
	{
		if (!snapOwner_.valid() || snapOwner_.id() != snapNode_) {
			cancelSnap();
			return;
		}
		const int node = snapNode_;
		int elapsed = timestampMs - snapStartMs_;
		if (elapsed < 0) elapsed = 0;
		const bool done = elapsed >= snapDurationMs_;
		const float t = done ? 1.0f : static_cast<float>(elapsed) / static_cast<float>(snapDurationMs_);
		const float eased = 1.0f - (1.0f - t) * (1.0f - t);
		const int next = snapFrom_ + static_cast<int>(std::lround(static_cast<float>(snapTo_ - snapFrom_) * eased));
		if (snapAxis_ == ScrollAxis::X) setScrollLeft(node, next);
		else setScrollTop(node, next);
		if (done) {
			cancelSnap();
			dispatchScrollSettled(node);
		}
	}

	// The page a released drag settles on: the nearest page edge, or the next
	// page in the fling's direction, never more than one page from where the
	// drag started.
	void settleOnPage(int nodeId, ScrollAxis axis)
	{
		Tree &tree = Tree::instance();
		const Node &node = tree.node(nodeId);
		const int page = axis == ScrollAxis::X ? node.layout.width : node.layout.height;
		if (page <= 0) return;
		const int cur = axis == ScrollAxis::X ? scrollLeft(nodeId) : scrollTop(nodeId);
		const int maxScroll = axis == ScrollAxis::X ? scrollMaxX(nodeId, node) : scrollMaxY(nodeId, node);
		const int lastPage = (maxScroll + page / 2) / page;
		const int startPage = (gestureStartScroll_ + page / 2) / page;
		int target = (cur + page / 2) / page;
		// A sixth of a page of drag turns the page, whichever way it went: half
		// a page (400 px on an 800 px pager) asked for a swipe nearly across
		// the screen.
		const int turn = page / kPageTurnDivisor;
		if (cur - gestureStartScroll_ >= turn) target = startPage + 1;
		else if (gestureStartScroll_ - cur >= turn) target = startPage - 1;
		const float v = releaseVelocity(axis);
		if (v < -kPageFlingVelocity) target = startPage + 1;
		else if (v > kPageFlingVelocity) target = startPage - 1;
		if (target > startPage + 1) target = startPage + 1;
		if (target < startPage - 1) target = startPage - 1;
		if (target < 0) target = 0;
		if (target > lastPage) target = lastPage;
		int targetScroll = target * page;
		if (targetScroll > maxScroll) targetScroll = maxScroll;
		startSnap(nodeId, axis, targetScroll);
	}

	// The finger's speed along `axis` over the last 100 ms, px/ms.
	float releaseVelocity(ScrollAxis axis) const
	{
		if (velocitySampleCount_ < 2) return 0.0f;
		auto sampleAt = [this](int back) -> const VelocitySample & {
			return velocitySamples_[(velocitySampleNext_ + kVelocitySampleCount - 1 - back) % kVelocitySampleCount];
		};
		const VelocitySample &newest = sampleAt(0);
		const VelocitySample *oldest = &newest;
		for (int back = 1; back < velocitySampleCount_; back++) {
			const VelocitySample &s = sampleAt(back);
			if (newest.timestampMs - s.timestampMs > 100) break;
			oldest = &s;
		}
		const int dt = newest.timestampMs - oldest->timestampMs;
		if (dt <= 0) return 0.0f;
		const int d = axis == ScrollAxis::X ? newest.x - oldest->x : newest.y - oldest->y;
		return static_cast<float>(d) / static_cast<float>(dt);
	}

	static void dispatchScrollSettled(int nodeId)
	{
		Tree &tree = Tree::instance();
		if (!tree.hasListenersForType("scroll")) return;
		gea::framework::events::PointerEvent event{};
		event.type = gea::framework::events::PointerEventType::Scroll;
		event.targetId = nodeId;
		event.bubbles = false;
		event.cancelable = false;
		tree.dispatchEvent(event);
	}

	// Whether the scroller has room to move content the way a finger moving in
	// direction `sign` (+1 right/down, -1 left/up) drags it.
	static bool canScrollToward(int nodeId, const Node &node, ScrollAxis axis, int sign)
	{
		const int cur = axis == ScrollAxis::X ? scrollLeft(nodeId) : scrollTop(nodeId);
		const int maxScroll = axis == ScrollAxis::X ? scrollMaxX(nodeId, node) : scrollMaxY(nodeId, node);
		return sign > 0 ? cur > 0 : cur < maxScroll;
	}

public:
	// Programmatic scroll of a `snap-page` scroller: animate rather than jump,
	// the way LVGL's tabview animates to a tab picked from its buttons.
	bool animateProgrammaticScroll(int nodeId, bool horizontal, int target)
	{
		if (!nodeSnapsToPages(nodeId)) return false;
		Tree &tree = Tree::instance();
		const Node &node = tree.node(nodeId);
		const int maxScroll = horizontal ? scrollMaxX(nodeId, node) : scrollMaxY(nodeId, node);
		if (target < 0) target = 0;
		if (target > maxScroll) target = maxScroll;
		startSnap(nodeId, horizontal ? ScrollAxis::X : ScrollAxis::Y, target);
		return true;
	}

private:
	InputController() = default;

	static bool pointInsideNodeHitArea(const Node &node, int x, int y)
	{
		if (node.layout.width <= 0 || node.layout.height <= 0) return false;

		int16_t xs[4], ys[4];
		ViewRenderer::transformedRectCorners(node,
		                                     false,
		                                     node.layout.x,
		                                     node.layout.y,
		                                     node.layout.width,
		                                     node.layout.height,
		                                     xs,
		                                     ys);
		int minX = xs[0];
		int maxX = xs[0];
		int minY = ys[0];
		int maxY = ys[0];
		for (int i = 1; i < 4; ++i) {
			minX = std::min(minX, static_cast<int>(xs[i]));
			maxX = std::max(maxX, static_cast<int>(xs[i]));
			minY = std::min(minY, static_cast<int>(ys[i]));
			maxY = std::max(maxY, static_cast<int>(ys[i]));
		}
		if (x < minX || x >= maxX || y < minY || y >= maxY) return false;

		bool hasNegative = false;
		bool hasPositive = false;
		for (int i = 0; i < 4; ++i) {
			const int j = (i + 1) & 3;
			const std::int64_t edgeX = static_cast<std::int64_t>(xs[j]) - xs[i];
			const std::int64_t edgeY = static_cast<std::int64_t>(ys[j]) - ys[i];
			const std::int64_t pointX = static_cast<std::int64_t>(x) - xs[i];
			const std::int64_t pointY = static_cast<std::int64_t>(y) - ys[i];
			const std::int64_t cross = edgeX * pointY - edgeY * pointX;
			if (cross < 0) hasNegative = true;
			if (cross > 0) hasPositive = true;
			if (hasNegative && hasPositive) return false;
		}
		return true;
	}

	int hitTestNodeId(int id, int x, int y, bool clipped = false, bool groupRoot = true, bool includePositioned = true)
	{
		Node &node = Tree::instance().nodes()[id];
		if (isStructuralNodeType(node.type) || node.computedStyle().display == 1 || isCollapsedFlexSubtree(node)) return -1;
		// CSS `pointer-events: none` — this node and its subtree are never the
		// target of a pointer event, so the hit-test falls through to whatever is
		// painted behind it. Without this, a decorative overlay image positioned
		// over interactive controls (e.g. the weather hero art over the city rail)
		// swallows their clicks. Matches the browser/DOM build, which honors it.
		if (node.computedStyle().pointer_events == 1) return -1;

		const bool inside = pointInsideNodeHitArea(node, x, y);
		if (LayoutEngine::isViewportFixed(node)) clipped = false;
		int clipX, clipY, clipW, clipH;
		overflowClipBounds(node, clipX, clipY, clipW, clipH);
		const bool outsideClip = x < clipX || y < clipY || x >= clipX + clipW || y >= clipY + clipH;
		const bool childClipped = clipped || (outsideClip && node.computedStyle().overflow != 0);
		if (childClipped && (!inside || clipped) && !LayoutEngine::containsViewportFixed(id)) return -1;

		const auto children = PaintOrder::collectChildren(id, groupRoot, includePositioned);
		for (auto child = children.rbegin(); child != children.rend(); ++child) {
			bool inheritedClip = childClipped, ignored = false;
			const Node *nodes = Tree::instance().nodes();
			for (int p = nodes[*child].parent; p >= 0 && p != id; p = nodes[p].parent) {
				const auto &ancestor = nodes[p];
				if (ancestor.computedStyle().pointer_events == 1) ignored = true;
				int ax, ay, aw, ah;
				overflowClipBounds(ancestor, ax, ay, aw, ah);
				if (ancestor.computedStyle().overflow && (x < ax || y < ay || x >= ax + aw || y >= ay + ah)) inheritedClip = true;
			}
			if (ignored) continue;
			const int result = hitTestNodeId(*child, x, y, inheritedClip, PaintOrder::isGroup(*child), PaintOrder::isContext(*child));
			if (result >= 0) return result;
		}

#if GEA_UI_SVG
		// Inside an <svg>, the target is the topmost shape under the point, by
		// its painted geometry; the svg itself when none is.
		if (inside && !clipped && svg::isRoot(node)) {
			const int shape = svg::hitTest(id, x, y);
			if (shape >= 0) return shape;
		}
#endif
		if (!inside || clipped || node.computedStyle().visibility != 0) return -1;
		return id;
	}

	int findScrollNodeId(int id, int x, int y, bool clipped = false, bool groupRoot = true, bool includePositioned = true)
	{
		Node &node = Tree::instance().nodes()[id];
		if (isStructuralNodeType(node.type) || node.computedStyle().display == 1 || isCollapsedFlexSubtree(node)) return -1;

		const bool inside = pointInsideNodeHitArea(node, x, y);
		if (LayoutEngine::isViewportFixed(node)) clipped = false;
		int clipX, clipY, clipW, clipH;
		overflowClipBounds(node, clipX, clipY, clipW, clipH);
		const bool outsideClip = x < clipX || y < clipY || x >= clipX + clipW || y >= clipY + clipH;
		const bool childClipped = clipped || (outsideClip && node.computedStyle().overflow != 0);
		if (childClipped && (!inside || clipped) && !LayoutEngine::containsViewportFixed(id)) return -1;

		const auto children = PaintOrder::collectChildren(id, groupRoot, includePositioned);
		for (auto child = children.rbegin(); child != children.rend(); ++child) {
			bool inheritedClip = childClipped, ignored = false;
			const Node *nodes = Tree::instance().nodes();
			for (int p = nodes[*child].parent; p >= 0 && p != id; p = nodes[p].parent) {
				const auto &ancestor = nodes[p];

				int ax, ay, aw, ah;
				overflowClipBounds(ancestor, ax, ay, aw, ah);
				if (ancestor.computedStyle().overflow && (x < ax || y < ay || x >= ax + aw || y >= ay + ah)) inheritedClip = true;
			}
			if (ignored) continue;
			const int result = findScrollNodeId(*child, x, y, inheritedClip, PaintOrder::isGroup(*child), PaintOrder::isContext(*child));
			if (result >= 0) return result;
		}

		if (!inside || clipped || node.computedStyle().visibility != 0) return -1;
		const bool scrollableVirtualList = node.type == NodeType::VirtualList && VirtualListRenderer::scrollMaxY(id) > 0;
		const bool scrollableView = node.type != NodeType::VirtualList && isViewLikeNodeType(node.type) &&
		                            (nodeCanScrollX(id, node) || nodeCanScrollY(id, node));
		return (scrollableVirtualList || scrollableView) ? id : -1;
	}

	static int scrollLeft(int nodeId)
	{
		Tree &tree = Tree::instance();
		if (nodeId < 0 || nodeId >= tree.nodeCount()) return 0;
		return tree.node(nodeId).type == NodeType::VirtualList ? 0 : tree.node(nodeId).layout.scroll_x;
	}

	static int scrollTop(int nodeId)
	{
		Tree &tree = Tree::instance();
		if (nodeId < 0 || nodeId >= tree.nodeCount()) return 0;
		return tree.node(nodeId).type == NodeType::VirtualList ? VirtualListRenderer::scrollTop(nodeId) : tree.node(nodeId).layout.scroll_y;
	}

	static int scrollMaxX(int nodeId, const Node &node)
	{
		(void)nodeId;
		return node.type == NodeType::VirtualList ? 0 : ViewRenderer::scrollMaxX(node);
	}

	static int scrollMaxY(int nodeId, const Node &node)
	{
		return node.type == NodeType::VirtualList ? VirtualListRenderer::scrollMaxY(nodeId) : ViewRenderer::scrollMaxY(node);
	}

	static bool nodeCanScrollX(int nodeId, const Node &node)
	{
		(void)nodeId;
		return node.type != NodeType::VirtualList && scrollsOverflowX(node.computedStyle()) && ViewRenderer::scrollMaxX(node) > 0;
	}

	static bool nodeCanScrollY(int nodeId, const Node &node)
	{
		if (node.type == NodeType::VirtualList) return VirtualListRenderer::scrollMaxY(nodeId) > 0;
		return scrollsOverflowY(node.computedStyle()) && ViewRenderer::scrollMaxY(node) > 0;
	}

	static bool nodeCanScrollAxis(int nodeId, const Node &node, ScrollAxis axis)
	{
		if (axis == ScrollAxis::X) return nodeCanScrollX(nodeId, node);
		if (axis == ScrollAxis::Y) return nodeCanScrollY(nodeId, node);
		return false;
	}

	static void setScrollLeft(int nodeId, int next)
	{
#if GEA_CSS_SCROLLING
		Tree &tree = Tree::instance();
		if (nodeId < 0 || nodeId >= tree.nodeCount()) return;
		Node &node = tree.node(nodeId);
		if (node.type == NodeType::VirtualList) return;
		if (next == node.layout.scroll_x) return;
		node.layout.scroll_x = static_cast<int32_t>(next);
		node.render.dirty = 1;
		node.render.layout_dirty = 1;
		// Horizontal scroll now has a scrollRect fast path (RootScrollOnlyRefresh
		// handles either axis), so it no longer forces the full clipped-replay
		// path via non_scroll_dirty — mirror the vertical setScrollTop path.
		tree.markScrollDirty(nodeId);
	#else
		(void)nodeId; (void)next;
#endif
}

	static void setScrollTop(int nodeId, int next)
	{
#if GEA_CSS_SCROLLING
		Tree &tree = Tree::instance();
		if (nodeId < 0 || nodeId >= tree.nodeCount()) return;
		if (tree.node(nodeId).type == NodeType::VirtualList) {
			VirtualListRenderer::setScrollTop(nodeId, next);
			return;
		}
		Node &node = tree.node(nodeId);
		if (next == node.layout.scroll_y) return;
		node.layout.scroll_y = static_cast<int32_t>(next);
		node.render.dirty = 1;
		node.render.layout_dirty = 1;
		tree.markScrollDirty(nodeId);
	#else
		(void)nodeId; (void)next;
#endif
}

	static style_color_t lightenNativeColor(style_color_t color)
	{
#if GEA_EMBEDDED_PIXEL_FORMAT == GEA_PIXEL_RGB565
		int r;
		int g;
		int b;
		gea::framework::graphics::pixel::unpackRgb565(color, &r, &g, &b);

		r += ((31 - r) * 6) / 32;
		g += ((63 - g) * 6) / 32;
		b += ((31 - b) * 6) / 32;

		return gea::framework::graphics::pixel::packRgb565Components(r, g, b);
#else
		int r, g, b, a;
		gea::framework::graphics::pixel::unpackNative8(color, &r, &g, &b, &a);
		return gea::framework::graphics::pixel::packNative8(
			r + ((255 - r) * 6) / 32, g + ((255 - g) * 6) / 32,
			b + ((255 - b) * 6) / 32, a);
#endif
	}

	static int findActiveTouchNodeId(int nodeId)
	{
		Tree &tree = Tree::instance();
		for (int current = nodeId; current >= 0 && current < tree.nodeCount(); current = tree.node(current).parent) {
			const Node &node = tree.node(current);
			if (node.computedStyle().has_active_bg || (node.computedStyle().has_bg && isNativeButtonNodeType(node.type))) return current;
		}
		return -1;
	}

	static int pressTargetForNode(int nodeId)
	{
		Tree &tree = Tree::instance();
		for (int current = nodeId; current >= 0 && current < tree.nodeCount(); current = tree.node(current).parent) {
			const int pressId = tree.pressId(current);
			if (pressId >= 0) return pressId;
		}
		return -1;
	}

	// A touched element (or any ancestor) that opts out of scrolling with a
	// `touch-action="none"` attribute claims the whole gesture — e.g. a
	// horizontal drag slider inside a vertical scroll list should set its value,
	// not scroll the list. Stops the scroll system from claiming this touch.
	static bool nodeChainDisablesScroll(int nodeId)
	{
		Tree &tree = Tree::instance();
		for (int current = nodeId; current >= 0 && current < tree.nodeCount(); current = tree.node(current).parent) {
			if (!tree.hasAttribute(current, "touch-action")) continue;
			const char *v = tree.getAttribute(current, "touch-action");
			if (v && std::strcmp(v, "none") == 0) return true;
		}
		return false;
	}

	bool clearActiveTouch()
	{
		if (activeTouchNode_ < 0) return false;
		if(!activeTouchOwner_.valid()||activeTouchOwner_.id()!=activeTouchNode_){activeTouchNode_=-1;activeTouchOwner_={};return false;}

		Node &node = Tree::instance().node(activeTouchNode_);
		const bool ownsActiveBackground =
		    node.computedStyle().bg_color == activeBackgroundColor_ &&
		    node.computedStyle().has_bg == activeHasBackground_;
		if (ownsActiveBackground) {
			node.mutableStyle().bg_color = savedBackgroundColor_;
			node.mutableStyle().has_bg = savedHasBackground_;
			node.render.dirty = 1;  // paint-only: press highlight restore
#if GEA_CSS_SCROLLING
			node.render.non_scroll_dirty = 1;
#endif
			Tree::instance().markNodeDisplayCommandsDirty(activeTouchNode_);
		}
		activeTouchNode_ = -1;activeTouchOwner_={};
		activeBackgroundColor_ = 0;
		activeHasBackground_ = 0;
		return ownsActiveBackground;
	}

	// --- Momentum-scroll helpers ----------------------------------------

	void pushVelocitySample(int x, int y)
	{
		velocitySamples_[velocitySampleNext_] =
		    VelocitySample{gea::framework::services::FrameScheduler::nowMs(), x, y};
		velocitySampleNext_ = (velocitySampleNext_ + 1) % kVelocitySampleCount;
		if (velocitySampleCount_ < kVelocitySampleCount) velocitySampleCount_++;
	}

	void resetVelocitySamples()
	{
		velocitySampleCount_ = 0;
		velocitySampleNext_ = 0;
	}

	// Vertical row-snap opt-in: a positive integer `snap-step` attribute on the
	// scrollable is the row pitch in px. 0 = no snapping (normal live scroll).
	int nodeSnapStepY(int nodeId) const
	{
		Tree &tree = Tree::instance();
		if (nodeId < 0 || nodeId >= tree.nodeCount()) return 0;
		if (!tree.hasAttribute(nodeId, "snap-step")) return 0;
		const char *attr = tree.getAttribute(nodeId, "snap-step");
		if (!attr) return 0;
		const int step = std::atoi(attr);
		return step > 0 ? step : 0;
	}

	bool nodeHasMomentumOptIn(int nodeId) const
	{
		Tree &tree = Tree::instance();
		// Momentum/fling is OPT-IN via the `momentum` attribute. The old
		// fling-by-default behavior generated long tails of post-release scroll
		// frames — on e-paper each one is a panel refresh, so an un-opted list
		// kept repainting seconds after the finger lifted.
		if (nodeId < 0 || nodeId >= tree.nodeCount()) return false;
		if (!tree.hasAttribute(nodeId, "momentum")) return false;
		const char *attr = tree.getAttribute(nodeId, "momentum");
		if (!attr) return true;
		if (std::strcmp(attr, "false") == 0) return false;
		if (std::strcmp(attr, "0") == 0) return false;
		return true;
	}

	void startMomentum(int scrollNode, ScrollAxis axis)
	{
		if (velocitySampleCount_ < 2) return;
		if (axis == ScrollAxis::None) return;
		Tree &tree = Tree::instance();
		if (scrollNode < 0 || scrollNode >= tree.nodeCount()) return;
		if (!nodeCanScrollAxis(scrollNode, tree.node(scrollNode), axis)) return;

		// Release velocity is the finger's speed over a short window
		// before lift-off, not over the whole ring: a flick
		// that started fast and slowed before release must launch at the slow
		// speed. The newest sample is the lift itself (pushed at pointer up),
		// so a pause before lifting counts as standing still. The window start
		// is interpolated between the two samples that straddle it, which
		// keeps the estimate independent of the touch report rate.
		auto sampleAt = [this](int back) -> const VelocitySample & {
			return velocitySamples_[(velocitySampleNext_ + kVelocitySampleCount - 1 - back) %
			                        kVelocitySampleCount];
		};
		auto along = [axis](const VelocitySample &s) {
			return static_cast<float>(axis == ScrollAxis::X ? s.x : s.y);
		};
		const VelocitySample &newest = sampleAt(0);
		// Up repeats the last position. On frame-polled displays one report
		// interval can consume the whole window. Include the last movement
		// even if it was much faster than the frame delivering Up. Count
		// the release gap in the speed and bound the lookback so holds stop.
		int windowMs = kVelocityWindowMs;
		if (velocitySampleCount_ >= 3) {
			const int releaseGap = newest.timestampMs - sampleAt(1).timestampMs;
			const int moveGap = sampleAt(1).timestampMs - sampleAt(2).timestampMs;
			constexpr int maxIntervalMs = 60;
			windowMs = std::clamp(releaseGap + std::min(moveGap, maxIntervalMs),
			                      kVelocityWindowMs, 2 * maxIntervalMs);
		}
		const int windowStartMs = newest.timestampMs - windowMs;
		int dtMs = 0;
		float deltaF = 0.0f;
		for (int back = 1; back < velocitySampleCount_; back++) {
			const VelocitySample &older = sampleAt(back);
			if (older.timestampMs > windowStartMs && back + 1 < velocitySampleCount_) continue;
			if (older.timestampMs >= windowStartMs) {
				// The ring does not reach back a whole window: use what it holds.
				dtMs = newest.timestampMs - older.timestampMs;
				deltaF = along(newest) - along(older);
				break;
			}
			const VelocitySample &newer = sampleAt(back - 1);
			const int span = newer.timestampMs - older.timestampMs;
			const float t = span > 0
			                    ? static_cast<float>(windowStartMs - older.timestampMs) / span
			                    : 1.0f;
			const float startPos = along(older) + (along(newer) - along(older)) * t;
			dtMs = windowMs;
			deltaF = along(newest) - startPos;
			break;
		}
		if (dtMs <= 0) return;

		const int nowMs = gea::framework::services::FrameScheduler::nowMs();

		const int delta = static_cast<int>(deltaF);
		float velocityPxPerMs = deltaF / static_cast<float>(dtMs);

		// Below ~0.2 px/ms = 200 px/sec over the release window the finger was
		// not flicking: a finger that stopped still rolls a few px as it lifts,
		// and launching that roll reads as the list moving on by itself.
		// A tap (no drag, weak velocity) also lands here, which is what we
		// want: a tap should NOT resume a stashed fling.
		if (std::fabs(velocityPxPerMs) < kMinFlingVelocity) {
			if (scrollTraceEnabled())
				std::fprintf(stderr, "[sc.start] t=%d reject v=%.3f win=%dms d=%d\n",
				             nowMs, velocityPxPerMs, dtMs, delta);
			carryOverVelocity_ = 0.0f;
			carryOverAxis_ = ScrollAxis::None;
			return;
		}

		const float carryAtLaunch = carryOverVelocity_;
		velocityPxPerMs *= kLaunchVelocityBoost;

		// iOS "re-flick to accelerate": if there was an in-flight fling and
		// the new flick goes in the same direction, add the leftover
		// velocity to the new one. Opposite direction → user is reversing
		// course, drop the stash.
		// Only a quick re-flick carries: a finger that caught the fling and held
		// or dragged slowly before lifting would otherwise launch faster than
		// it moved.
		if (carryOverAxis_ == axis && carryOverVelocity_ != 0.0f &&
		    nowMs - pointerDownMs_ <= kCarryOverWindowMs &&
		    (carryOverVelocity_ > 0.0f) == (velocityPxPerMs > 0.0f)) {
			velocityPxPerMs += carryOverVelocity_ * kCarryOverBoost;
		}
		carryOverVelocity_ = 0.0f;
		carryOverAxis_ = ScrollAxis::None;

		// Cap absolute velocity so successive rapid flicks can't chain into
		// an absurd speed. iOS can hit very high projected speeds; allow
		// that headroom while still bounding pathological repeated flicks.
		if (velocityPxPerMs > kMaxMomentumVelocity) velocityPxPerMs = kMaxMomentumVelocity;
		else if (velocityPxPerMs < -kMaxMomentumVelocity) velocityPxPerMs = -kMaxMomentumVelocity;

		momentumNode_ = scrollNode;momentumOwner_=NodeHandle(scrollNode);
		momentumAxis_ = axis;
		momentumVelocity_ = velocityPxPerMs;
		momentumLastTickMs_ = nowMs;
		momentumScrollAccum_ = 0.0f;
		treeState().inputTickRequired = true;
		if (scrollTraceEnabled())
			std::fprintf(stderr, "[sc.start] t=%d v=%.3f win=%dms d=%d carry=%.3f node=%d\n",
			             nowMs, velocityPxPerMs, dtMs, delta, carryAtLaunch, scrollNode);
	}

	void cancelMomentum()
	{
		momentumNode_ = -1;momentumOwner_={};
		momentumAxis_ = ScrollAxis::None;
		momentumVelocity_ = 0.0f;
		momentumScrollAccum_ = 0.0f;
		treeState().inputTickRequired = snapNode_ >= 0;
	}

	struct VelocitySample {
		int timestampMs;
		int x;
		int y;
	};
	static constexpr int kVelocitySampleCount = 8;
	static constexpr int kVelocityWindowMs = 50;
	static constexpr float kLaunchVelocityBoost = GEA_SCROLL_MOMENTUM_LAUNCH_BOOST;
	static constexpr float kCarryOverBoost = GEA_SCROLL_MOMENTUM_CARRY_BOOST;
	static constexpr int kCarryOverWindowMs = 250;
	static constexpr float kMaxMomentumVelocity = GEA_SCROLL_MOMENTUM_MAX_VELOCITY;  // px/ms
	static constexpr float kMinFlingVelocity = GEA_SCROLL_MOMENTUM_MIN_VELOCITY;     // px/ms
	static constexpr float kMomentumDecayMs = GEA_SCROLL_MOMENTUM_DECAY_MS;
	static constexpr float kStopVelocity = GEA_SCROLL_MOMENTUM_STOP_VELOCITY;        // px/ms

	NodeHandle activeTouchOwner_,activeScrollOwner_,momentumOwner_,hoveredOwner_;
	int activeTouchNode_ = -1;
	style_color_t savedBackgroundColor_ = 0;
	std::int8_t savedHasBackground_ = 0;
	style_color_t activeBackgroundColor_ = 0;
	std::int8_t activeHasBackground_ = 0;
	int activeScrollNode_ = -1;
	int snapAccumDy_ = 0;
	ScrollAxis activeScrollAxis_ = ScrollAxis::None;
	int scrollLastX_ = 0;
	int scrollLastY_ = 0;
	int downX_ = 0;
	int downY_ = 0;
	int gestureStartScroll_ = 0;

	// Page-snap animation state (snap-page scrollers).
	// LVGL v8's LV_INDEV_DEF_SCROLL_LIMIT: the axis is decided only once the
	// finger is more than this far from where it landed, and a tie goes
	// vertical (lv_indev_scroll.c). At 6 px a finger's landing jitter often
	// read as horizontal and handed a vertical scroll to the tab pager, which
	// then slid the whole screen sideways and snapped back.
	static constexpr int kAxisSlopPx = 10;
	static constexpr int kSnapSpeedPxPerS = 400;
	static constexpr int kSnapMinMs = 200;
	static constexpr int kSnapMaxMs = 400;
	static constexpr float kPageFlingVelocity = 0.3f;  // px/ms
	static constexpr int kPageTurnDivisor = 6;  // drag of page / 6 turns a page
	NodeHandle snapOwner_;
	int snapNode_ = -1;
	ScrollAxis snapAxis_ = ScrollAxis::None;
	int snapFrom_ = 0;
	int snapTo_ = 0;
	int snapStartMs_ = 0;
	int snapDurationMs_ = 0;

	// Momentum-scroll state.
	VelocitySample velocitySamples_[kVelocitySampleCount] = {};
	int velocitySampleCount_ = 0;
	int velocitySampleNext_ = 0;
	int momentumNode_ = -1;
	ScrollAxis momentumAxis_ = ScrollAxis::None;
	float momentumVelocity_ = 0.0f;   // px/ms in finger movement direction
	int momentumLastTickMs_ = 0;
	float momentumScrollAccum_ = 0.0f;

	// Leftover fling velocity at the moment a new pointerDown lands.
	// Folded into the next flick if same-direction so successive flicks
	// accelerate (iOS-style).
	float carryOverVelocity_ = 0.0f;
	int pointerDownMs_ = 0;
	ScrollAxis carryOverAxis_ = ScrollAxis::None;
};

}  // namespace

int Tree::hitTest(int x, int y)
{
	return InputController::instance().hitTest(x, y);
}

int Tree::hitTestNode(int x, int y)
{
	return InputController::instance().hitTestNode(x, y);
}

int Tree::pointerHover(int x, int y)
{
	auto &state = treeState();
	const int target = x < 0 || y < 0 ? -1 : hitTestNode(x, y);
	if (target != state.hoveredNodeId || target != InputController::instance().hoveredId()) {
		state.hoveredNodeId = target;InputController::instance().setHoveredOwner(target);
		StyleSheet::instance().hoverChanged();
	}
	return target;
}

bool Tree::isHovered(int node) const
{
	const auto &state = treeState();
	const int target = InputController::instance().hoveredId();
	return target >= 0 && target < state.nodeCount && state.nodeActive[target] &&
	       containsNode(mountedRoot(), target) && containsNode(node, target);
}

void retirePointerInputForSubtrees(const InputRetirementRoots &removed,const InputRetirementRoots &retained)
{InputController::instance().retireSubtrees(removed,retained);}
void cancelPrimaryPointerInput(){InputController::instance().cancelActiveGesture();}

void Tree::pointerDown(int x, int y)
{
	InputController::instance().pointerDown(x, y);
}

int Tree::pointerMove(int x, int y)
{
	return InputController::instance().pointerMove(x, y);
}

int Tree::pointerUp()
{
	return InputController::instance().pointerUp();
}

bool Tree::scrollByKeyStep(int dy)
{
	return InputController::instance().scrollFirstContainerY(dy);
}

bool animateSnapPageScroll(int node, bool horizontal, int target)
{
	return InputController::instance().animateProgrammaticScroll(node, horizontal, target);
}

bool Tree::keyStepScrollMetrics(int *scrollTop, int *scrollMax)
{
	return InputController::instance().firstContainerYMetrics(scrollTop, scrollMax);
}

void Tree::tickInput(int timestampMs)
{
	InputController::instance().tick(timestampMs);
}

void Tree::resetInput()
{
	InputController::instance().reset();
}

#if GEA_UI_INPUT_NODES
namespace { ControlCommit activeInputCommit; }
bool Tree::activeInputAdmitted() const {return activeInputCommit.admitted(activeInputId());}
void Tree::markActiveInputEdited(){activeInputCommit.edited(activeInputId());}
void Tree::commitActiveInput(){activeInputCommit.commit();}
#else
bool Tree::activeInputAdmitted() const{return false;}
void Tree::markActiveInputEdited(){}
void Tree::commitActiveInput(){}
#endif

int Tree::activeInputId() const
{
	#if GEA_UI_INPUT_NODES
 const int id=treeState().activeInputId;
 return activeInputCommit.owns(id)?id:-1;
#else
 return -1;
#endif
}

void Tree::setActiveInput(int nodeId)
{
#if GEA_UI_INPUT_NODES
	auto &state = treeState();
	if (nodeId < -1 || nodeId >= state.nodeCount) nodeId = -1;
	if (state.activeInputId == nodeId && (nodeId<0 || activeInputCommit.admitted(nodeId))) return;
	const int previousId = activeInputId();
 const NodeHandle previousOwner(previousId),nextOwner(nodeId);
	auto previousCommit = activeInputCommit;
	activeInputCommit.begin(nodeId);
	state.activeInputId = nodeId;
	state.caretVisible = true;
	state.caretLastFlipMs = state.lastFrameMs;
	state.caretPos = -1;
	state.pwdRevealUntilMs = 0;
	state.pwdRevealFrom = state.pwdRevealTo = 0;
	// Both the old input (caret needs to disappear) and the new input
	// (caret needs to appear) must be re-recorded AND their screen rects
	// flushed. Without render.dirty + nodeCommandDirty the rebuilt
	// display list drops/adds the caret command but the dirty-region
	// tracker leaves the old pixels on the panel.
	auto markInputDirty = [&](int id) {
		if (id < 0 || id >= state.nodeCount) return;
		Node &n = state.nodes[id];
		n.render.dirty = 1;
		n.render.layout_dirty = 1;
#if GEA_CSS_SCROLLING
		n.render.non_scroll_dirty = 1;
#endif
		state.nodeCommandDirty[id] = 1;
	};
	markInputDirty(previousId);
	markInputDirty(nodeId);
	// NOTE: previously this also flipped `inputTickRequired` to mirror the
	// keyboard-active state. That field belongs to the momentum-scroll
	// InputController — touching it from here was canceling in-flight scroll
	// ticks every time a Press landed on a non-input, which broke tap
	// responsiveness on ESP32. The caret has its own redraw signal via
	// `displayListDirty`; the keyboard subsystem decides activity in
	// notifyActiveInputChanged.
	state.displayListDirty = true;
	// All state writes precede reentrant user callbacks.
	previousCommit.commit();
 // Capture allocation owners, never reconstruct authority after callbacks.
 auto stillCurrent=[&](){return nodeId<0?activeInputId()<0:(nextOwner.valid()&&activeInputId()==nextOwner.id());};
 auto emitFocus=[&](const NodeHandle&owner,gea::framework::events::PointerEventType type){if(!owner.valid())return;gea::framework::events::PointerEvent event{};event.type=type;event.targetId=owner.id();event.cancelable=false;dispatchEvent(event);};
 if(stillCurrent()&&previousOwner.valid())emitFocus(previousOwner,gea::framework::events::PointerEventType::FocusOut);
 if(stillCurrent()&&nextOwner.valid())emitFocus(nextOwner,gea::framework::events::PointerEventType::FocusIn);
#endif
}

bool Tree::activeInputCaretVisible() const
{
	return treeState().caretVisible;
}

#if GEA_UI_INPUT_NODES
namespace {
void markActiveInputRepaint(TreeState &state)
{
	const int id = state.activeInputId;
	if (id < 0 || id >= state.nodeCount) return;
	state.nodeCommandDirty[id] = 1;
	state.displayListDirty = true;
	Node &n = state.nodes[id];
	n.render.dirty = 1;
	n.render.layout_dirty = 1;
#if GEA_CSS_SCROLLING
	n.render.non_scroll_dirty = 1;
#endif
}
}  // namespace
#endif

int Tree::activeInputCaret() const
{
#if GEA_UI_INPUT_NODES
	const auto &state = treeState();
	if (state.activeInputId < 0) return 0;
	const char *value = const_cast<Tree *>(this)->getAttribute(state.activeInputId, "value");
	const int len = value ? static_cast<int>(std::strlen(value)) : 0;
	if (state.caretPos < 0 || state.caretPos > len) return len;
	return state.caretPos;
#else
	return 0;
#endif
}

void Tree::setActiveInputCaret(int pos)
{
#if GEA_UI_INPUT_NODES
	auto &state = treeState();
	if (state.activeInputId < 0) return;
	state.caretPos = pos < 0 ? 0 : pos;
	state.caretVisible = true;
	state.caretLastFlipMs = state.lastFrameMs;
	markActiveInputRepaint(state);
#else
	(void)pos;
#endif
}

namespace {
// lv_textarea's pwd_show_time: the last typed characters stay in clear this long.
constexpr int kPasswordShowMs = 1500;
// pwdRevealUntilMs while the reveal waits for its first frame tick.
constexpr int kPasswordRevealPending = -1;
}

void Tree::noteActiveInputTyped(int from, int to)
{
#if GEA_UI_INPUT_NODES
	auto &state = treeState();
	if (state.pwdRevealUntilMs != 0 && from == state.pwdRevealTo) {
		state.pwdRevealTo = to;  // the same burst: keep showing it
	} else {
		state.pwdRevealFrom = from;
		state.pwdRevealTo = to;
	}
	// The timer starts at the next frame tick, not at lastFrameMs: a key tap
	// lands between frames, and once the screen goes idle lastFrameMs can be
	// seconds old -- lastFrameMs + 1500 was already past, so the very next
	// tick turned the character into a bullet before it was ever drawn.
	state.pwdRevealUntilMs = kPasswordRevealPending;
#else
	(void)from;
	(void)to;
#endif
}

bool Tree::inputPasswordReveal(int id, int *from, int *to) const
{
#if GEA_UI_INPUT_NODES
	const auto &state = treeState();
	if (id != state.activeInputId || state.pwdRevealUntilMs == 0 || state.pwdRevealTo <= state.pwdRevealFrom) return false;
	*from = state.pwdRevealFrom;
	*to = state.pwdRevealTo;
	return true;
#else
	(void)id; (void)from; (void)to;
	return false;
#endif
}

void Tree::tickInputCaret(int timestampMs)
{
#if GEA_UI_INPUT_NODES
	auto &state = treeState();
	if (state.activeInputId < 0) {
		state.caretVisible = false;
		return;
	}
	// The password characters typed last turn to bullets once their time is up.
	if (state.pwdRevealUntilMs == kPasswordRevealPending) {
		state.pwdRevealUntilMs = (timestampMs > 0 ? timestampMs : 1) + kPasswordShowMs;
	} else if (state.pwdRevealUntilMs != 0 && timestampMs >= state.pwdRevealUntilMs) {
		state.pwdRevealUntilMs = 0;
		state.pwdRevealFrom = state.pwdRevealTo = 0;
		markActiveInputRepaint(state);
	}
	// lv_theme_default's cursor: anim_time 400 ms per phase.
	constexpr int kCaretBlinkMs = 400;
	if (state.caretLastFlipMs == 0) state.caretLastFlipMs = timestampMs;
	if (timestampMs - state.caretLastFlipMs >= kCaretBlinkMs) {
		state.caretVisible = !state.caretVisible;
		state.caretLastFlipMs = timestampMs;
		// Three flags, all required:
		//   - nodeCommandDirty: tells the direct-replay path that this
		//     node needs re-recording on the next refresh
		//   - displayListDirty: forces a full rebuild (skipping direct-
		//     replay) — InputRenderer reads activeInputCaretVisible
		//     fresh on each record so we always get the latest blink
		//     phase in the output DrawText / FillRect commands
		//   - render.dirty + non_scroll_dirty: tells the per-frame
		//     dirty-region tracker that the input's rect needs to be
		//     pushed to the panel. Without this the commands change
		//     but the screen doesn't (the framework decides the
		//     bounding box hasn't moved so nothing needs to flush).
		state.nodeCommandDirty[state.activeInputId] = 1;
		state.displayListDirty = true;
		Node &n = state.nodes[state.activeInputId];
		n.render.dirty = 1;
		n.render.layout_dirty = 1;
#if GEA_CSS_SCROLLING
		n.render.non_scroll_dirty = 1;
#endif
	}
#endif
}

}  // namespace gea::embedded::ui
