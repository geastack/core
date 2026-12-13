// SPDX-License-Identifier: Apache-2.0
// The <lottie> element: playback of a compiled Lottie program
// (docs/lottie-format.md) and the display command that draws it.
#include "lottie_element.h"

#include "display.h"
#include "internal.h"
#include "lottie_player.h"
#include "tree_state.h"
#include "svg_element.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace gea::host {
// The app's embedded assets, as <img src> reads them (host/image.cpp).
bool programAssetLookup(const char *path, const unsigned char **data, unsigned long *length);
}

namespace gea::embedded::ui {

namespace {

using gea::framework::lottie::Program;

enum class State : std::uint8_t { Loading, Playing, Paused, Stopped, Completed, Error };
constexpr const char *kStateNames[] = {"loading", "playing", "paused", "stopped", "completed", "error"};

struct Segment {
	int from = 0;
	int to = 0;  // inclusive
	int length() const { return to - from + 1; }
};

// Node-local pixels, inclusive.
struct Box {
	int x0 = 0, y0 = 0, x1 = -1, y1 = -1;
	bool empty() const { return x1 < x0 || y1 < y0; }
	Box join(const Box &other) const
	{
		if (empty()) return other;
		if (other.empty()) return *this;
		return {std::min(x0, other.x0), std::min(y0, other.y0), std::max(x1, other.x1), std::max(y1, other.y1)};
	}
};

struct Player {
	Program program;
	gea::framework::lottie::FrameCache pose;
	std::string src;
	State state = State::Loading;
	bool autoplay = false;
	int plays = 1;  // 0 plays forever
	double speed = 1;
	bool reverse = false;
	Segment segment;  // playing now
	std::vector<Segment> queue;
	int index = 0;     // frames into the segment, in play direction
	double phase = 0;  // fraction of a frame not yet played
	int playsDone = 0;
	int lastMs = -1;
	int shownFrame = -1;  // last frame the `frame` event reported
	float drawn = -1;       // stored frame on screen (Program::resolve)
	float split = .5f;
	Box drawnBox;
	Box damage;
};

struct Event {
	int node;
	const char *type;
	int frame;
	std::string detail;
};

std::unordered_map<int, Player> &players()
{
	static std::unordered_map<int, Player> map;
	return map;
}

// Raised during attribute writes, method calls and ticks; dispatched at the
// end of the next tick so app callbacks never run inside engine bookkeeping.
// Players and events change only on the UI thread; paint, which may run on
// two cores at once, only reads them.
std::vector<Event> &pendingEvents()
{
	static std::vector<Event> events;
	return events;
}

Player *playerOf(int node)
{
	auto found = players().find(node);
	return found == players().end() ? nullptr : &found->second;
}

Player *loadedPlayer(int node)
{
	Player *player = playerOf(node);
	return player && player->program.valid() ? player : nullptr;
}

// Plays toward the segment's start: reverse direction, or a negative speed
// (lottie-web plays backward at setSpeed(-1)); both together play forward.
bool backward(const Player &p)
{
	return p.reverse != (p.speed < 0);
}

int frameNow(const Player &p)
{
	return backward(p) ? p.segment.to - p.index : p.segment.from + p.index;
}

// Events and segment boundaries still use authored frames. Sample the
// continuous tracks at display time without crossing into another segment.
float sampleNow(const Player &p)
{
	const int frame = frameNow(p);
	if (!p.program.interpolates() || p.index + 1 >= p.segment.length()) return frame;
	return static_cast<float>(frame + (backward(p) ? -p.phase : p.phase));
}

// Changes direction or speed keeping the frame on screen: the index counts
// from the other end of the segment once playback turns around.
void turn(Player &p, bool reverse, double speed)
{
	const bool was = backward(p);
	p.reverse = reverse;
	p.speed = speed;
	if (backward(p) != was) {
		const double phase = p.program.interpolates() && p.index + 1 < p.segment.length() ? p.phase : 0;
		p.index = p.segment.length() - 1 - p.index;
		if (p.program.interpolates()) {
			if (phase > 0) --p.index;
			p.phase = phase > 0 ? 1 - phase : 0;
		}
	}
}

void raise(int node, const char *type, std::string detail = {})
{
	const Player *player = playerOf(node);
	pendingEvents().push_back({node, type, player && player->program.valid() ? frameNow(*player) : 0, std::move(detail)});
}

// A segment's end is exclusive, like lottie-web's playSegments.
Segment segmentOf(const Player &p, double from, double to)
{
	const int count = p.program.frameCount();
	int a = std::clamp(static_cast<int>(std::lround(from)), 0, count - 1);
	int b = std::clamp(static_cast<int>(std::lround(to)), 0, count);
	if (a > b) std::swap(a, b);
	return {a, std::max(a, b - 1)};
}

// The segment-from/to attributes, else the whole animation.
Segment baseSegment(int node, const Player &p)
{
	auto &tree = Tree::instance();
	const bool hasFrom = tree.hasAttribute(node, "segment-from");
	const bool hasTo = tree.hasAttribute(node, "segment-to");
	const double from = hasFrom ? std::atof(tree.getAttribute(node, "segment-from")) : 0;
	const double to = hasTo ? std::atof(tree.getAttribute(node, "segment-to")) : p.program.frameCount();
	return segmentOf(p, from, to);
}

// A null value is a removed attribute.
bool enabled(const char *value)
{
	return value && (value[0] == '\0' || std::strcmp(value, "true") == 0);
}

// A number counts repeats after the first play, as in lottie-web.
int playsOf(const char *value)
{
	if (!value) return 1;
	if (value[0] == '\0' || std::strcmp(value, "true") == 0) return 0;
	if (std::strcmp(value, "false") == 0) return 1;
	return std::max(0, std::atoi(value)) + 1;
}

// The node's content box, node-local: the animation draws inside padding and
// borders, as an <img> does.
struct ContentBox {
	int x, y, w, h;
};

ContentBox contentOf(const Node &n)
{
	const auto &style = n.computedStyle();
	return {boxInset(style, 3), boxInset(style, 0), std::max(0, n.layout.width - boxInsets(style, true)),
	        std::max(0, n.layout.height - boxInsets(style, false))};
}

struct Fit {
	float x, y, scale;
};

Fit fitOf(const Program &program, int width, int height)
{
	const float scale = std::min(static_cast<float>(width) / program.width(), static_cast<float>(height) / program.height());
	return {(width - program.width() * scale) / 2, (height - program.height() * scale) / 2, scale};
}

// Node-local pixels the frame paints, within the content box.
Box boxOf(const Player &p, gea::framework::lottie::Box box, const Node &n)
{
	const ContentBox content = contentOf(n);
	if (box.empty() || content.w <= 0 || content.h <= 0) return {};
	const Fit fit = fitOf(p.program, content.w, content.h);
	return {content.x + std::max(0, static_cast<int>(std::floor(fit.x + box.x0 * fit.scale))),
	        content.y + std::max(0, static_cast<int>(std::floor(fit.y + box.y0 * fit.scale))),
	        content.x + std::min(content.w - 1, static_cast<int>(std::ceil(fit.x + box.x1 * fit.scale)) - 1),
	        content.y + std::min(content.h - 1, static_cast<int>(std::ceil(fit.y + box.y1 * fit.scale)) - 1)};
}

// Repaints the node when the frame now due draws differently from the one on
// screen; frames stored as "same as previous" cost nothing.
bool redraw(int node, Player &p)
{
	const float frame = sampleNow(p);
	if (frame == p.drawn) return false;
	const float resolved = p.program.resolveSample(frame);
	if (resolved == p.drawn) return false;
	gea::framework::lottie::FrameDamage changes;
	const auto bounds = gea::framework::lottie::prepareFrame(p.pose, p.program, frame, &changes);
	const auto &n = Tree::instance().node(node);
	const Box box = boxOf(p, bounds, n);
	const Box dirty = changes.incremental ? boxOf(p, changes.box, n) : p.drawnBox.join(box);
	p.drawnBox = box;
	p.drawn = resolved;
	if (dirty.empty()) return false;
	p.damage = p.damage.join(dirty);
	// The command is unchanged, only the frame it draws: a content-only repaint.
	Tree::instance().markCanvasDirty(node);
	return true;
}

// Raises `marker` for each marker range playback just entered from `previous`.
void raiseMarkers(int node, const Player &p, int previous)
{
	const int frame = frameNow(p);
	for (std::uint16_t i = 0; i < p.program.markerCount(); i++) {
		const auto marker = p.program.marker(i);
		const auto inside = [&](int f) { return f >= marker.from && f < marker.to; };
		if (inside(frame) && !inside(previous)) raise(node, "marker", marker.name);
	}
}

void setState(int node, Player &p, State state)
{
	if (p.state == state) return;
	p.state = state;
	if (state == State::Playing) raise(node, "play");
	if (state == State::Paused) raise(node, "pause");
	if (state == State::Stopped) raise(node, "stop");
}

void start(int node, Player &p, Segment segment)
{
	p.segment = segment;
	p.index = 0;
	p.phase = 0;
	p.playsDone = 0;
	p.lastMs = -1;
	setState(node, p, State::Playing);
	raiseMarkers(node, p, -1);
	redraw(node, p);
}

// One frame forward in play direction: the end of a pass moves to the next
// queued segment, loops, or completes.
void step(int node, Player &p)
{
	const int previous = frameNow(p);
	if (p.index + 1 < p.segment.length()) {
		p.index++;
	} else if (!p.queue.empty()) {
		p.segment = p.queue.front();
		p.queue.erase(p.queue.begin());
		p.index = 0;
		p.playsDone = 0;
	} else if (p.plays == 0 || ++p.playsDone < p.plays) {
		p.index = 0;
		raise(node, "loopcompleted");
	} else {
		p.state = State::Completed;
		raise(node, "complete");
		return;
	}
	raiseMarkers(node, p, previous);
}

void advance(int node, Player &p, int timestampMs)
{
	if (p.lastMs < 0) p.lastMs = timestampMs;
	p.phase += (timestampMs - p.lastMs) / 1000.0 * p.program.fps() * std::fabs(p.speed);
	p.lastMs = timestampMs;
	const int frames = static_cast<int>(p.phase);
	p.phase -= frames;
	// At most one pass per tick: a stalled frame loop would otherwise replay
	// every loop it missed, each raising its own events.
	for (int i = std::min(frames, p.segment.length()); i > 0 && p.state == State::Playing; i--) step(node, p);
}

void load(int node, Player &p, const char *src)
{
	p = Player{};
	p.src = src ? src : "";
	auto &tree = Tree::instance();
	const unsigned char *data = nullptr;
	unsigned long length = 0;
	if (!gea::host::programAssetLookup(p.src.c_str(), &data, &length) || !p.program.load(data, static_cast<std::uint32_t>(length))) {
		p.state = State::Error;
		raise(node, "error", "cannot load Lottie program " + p.src);
		return;
	}
	p.state = State::Stopped;
	const auto attribute = [&](const char *name) { return tree.hasAttribute(node, name) ? tree.getAttribute(node, name) : nullptr; };
	p.plays = playsOf(attribute("loop"));
	p.speed = attribute("speed") ? std::atof(attribute("speed")) : 1;
	p.reverse = std::strcmp(tree.getAttribute(node, "direction"), "reverse") == 0;
	p.autoplay = enabled(attribute("autoplay"));
	p.segment = baseSegment(node, p);
	// The first frame shows without a `frame` event; lottie-web raises
	// enterFrame only once playback or a seek moves it.
	p.shownFrame = frameNow(p);
	raise(node, "ready");
	// Reduced motion holds autoplay; the first frame still shows.
	if (p.autoplay && !gea::platform::display::Display::prefersReducedMotion()) start(node, p, p.segment);

	// The intrinsic size is the program's.
	Node &n = tree.nodes()[node];
	n.render.dirty = 1;
	n.render.layout_dirty = 1;
#if GEA_CSS_SCROLLING
	n.render.non_scroll_dirty = 1;
#endif
	tree.markDisplayListDirty();
}

void dispatch(const Event &e)
{
	auto &tree = Tree::instance();
	if (!tree.hasListenersForType(e.type) || e.node >= tree.nodeCount() || !treeState().nodeActive[e.node]) return;
	gea::framework::events::PointerEvent event{};
	// No PointerEventType names these; the subscriber spelling is the type.
	event.subscriberTypeName = e.type;
	event.targetId = e.node;
	event.cancelable = false;
	event.currentFrame = e.frame;
	event.detail = e.detail;
	tree.dispatchEvent(event);
}

}  // namespace

void LottieRenderer::configureAttribute(int node, const char *name, const char *value)
{
	if (std::strcmp(name, "src") == 0) {
		if (!value) {
			players().erase(node);
			Tree::instance().markDisplayListDirty();
			return;
		}
		Player &p = players()[node];
		if (p.state == State::Loading || p.src != value) load(node, p, value);
		return;
	}
	Player *p = loadedPlayer(node);
	if (!p) return;
	if (std::strcmp(name, "loop") == 0) p->plays = playsOf(value);
	else if (std::strcmp(name, "speed") == 0) turn(*p, p->reverse, value ? std::atof(value) : 1);
	else if (std::strcmp(name, "direction") == 0) turn(*p, value && std::strcmp(value, "reverse") == 0, p->speed);
	else if (std::strcmp(name, "segment-from") == 0 || std::strcmp(name, "segment-to") == 0) {
		p->segment = baseSegment(node, *p);
		p->index = std::min(p->index, p->segment.length() - 1);
		redraw(node, *p);
	} else if (std::strcmp(name, "autoplay") == 0) {
		p->autoplay = enabled(value);
		if (p->autoplay && p->state == State::Stopped && !gea::platform::display::Display::prefersReducedMotion())
			start(node, *p, p->segment);
	}
}

void LottieRenderer::layout(int node)
{
	Node &n = Tree::instance().nodes()[node];
	const Player *p = loadedPlayer(node);
	if (!p) return;
	const auto &style = n.computedStyle();
	if (style.width == kUnset && style.width_percent == kUnset && style.width_expression < 0)
		n.layout.width = p->program.width() + boxInsets(style, true);
	if (style.height == kUnset && style.height_percent == kUnset && style.height_expression < 0)
		n.layout.height = p->program.height() + boxInsets(style, false);
	n.layout.width = clampBorderBoxSize(style, n.layout.width, true);
	n.layout.height = clampBorderBoxSize(style, n.layout.height, false);
}

void LottieRenderer::record(const Node &node)
{
	const int id = static_cast<int>(&node - Tree::instance().nodes());
	Player *p = loadedPlayer(id);
	if (!p || node.layout.width <= 0 || node.layout.height <= 0) return;
	const ContentBox content = contentOf(node);
	if (content.w <= 0 || content.h <= 0) return;
	DisplayCommand *cmd = DisplayList::instance().append();
	if (!cmd) return;
	cmd->type = DisplayCommandType::DrawLottie;
	cmd->bx = node.layout.x;
	cmd->by = node.layout.y;
	cmd->bw = node.layout.width;
	cmd->bh = node.layout.height;
	cmd->lottie = {static_cast<std::int16_t>(id), static_cast<std::int16_t>(node.layout.x + content.x),
	               static_cast<std::int16_t>(node.layout.y + content.y), static_cast<std::int16_t>(content.w),
	               static_cast<std::int16_t>(content.h)};
	const float frame = sampleNow(*p);
	p->drawn = p->program.resolveSample(frame);
	p->drawnBox = boxOf(*p, gea::framework::lottie::prepareFrame(p->pose, p->program, frame), node);
}

void LottieRenderer::paint(const DisplayCommand &c, [[maybe_unused]] bool allowSplit)
{
	Player *p = loadedPlayer(c.lottie.nodeId);
	auto *canvas = gea::platform::display::Display::canvas();
	if (!p || !canvas) return;
	const Fit fit = fitOf(p->program, c.lottie.w, c.lottie.h);
	// Through the display, like the replay's own clips, so it narrows this band's clip.
	gea::platform::display::Display::pushClip(c.lottie.x, c.lottie.y, c.lottie.w, c.lottie.h);
	const float frame = sampleNow(*p);
	const float x = c.lottie.x + fit.x, y = c.lottie.y + fit.y;
	bool split = false;
#if GEA_SVG_PARALLEL_PAINT && !GEA_PIXEL_STORAGE_PACKED
	int left, top, right, bottom;
	canvas->currentClip(&left, &top, &right, &bottom);
	// Small regions cost less to paint inline. Never subdivide a display band.
	if (allowSplit && p->pose && bottom - top + 1 >= 96 && (right - left + 1) * (bottom - top + 1) >= 48000) {
		struct Band {
			const gea::framework::graphics::Canvas *canvas;
			const Player *player;
			float frame, x, y, scale;
		} band{canvas, p, frame, x, y, fit.scale};
		auto rows = [](void *ptr, int first, int end) {
			auto &job = *static_cast<Band *>(ptr);
			// A Canvas view shares pixels but owns its clip and dirty list.
			// The parent marks the region only after both workers finish.
			auto view = *job.canvas;
			view.resetDirty();
			view.pushClip(0, first, view.width(), end - first);
			gea::framework::lottie::drawFrame(view, job.player->program, job.frame, job.x, job.y, job.scale, job.player->pose.get());
		};
		split = svg::splitRows(rows, &band, top, bottom + 1, p->split);
		if (split) canvas->markDirty(left, top, right, bottom);
	}
#endif
	if (!split)
		gea::framework::lottie::drawFrame(*canvas, p->program, frame, x, y, fit.scale, p->pose.get());
	gea::platform::display::Display::popClip();
}

bool LottieRenderer::tick(int timestampMs)
{
	bool changed = false;
	for (auto &[node, p] : players()) {
		if (!p.program.valid()) continue;
		if (p.state == State::Playing) {
			advance(node, p, timestampMs);
			changed = redraw(node, p) || changed;
		}
		// Every frame change, seeks included, like lottie-web's enterFrame.
		if (frameNow(p) != p.shownFrame) {
			p.shownFrame = frameNow(p);
			raise(node, "frame");
		}
	}
	// Handlers may raise more events: dispatch a swapped-out batch, keeping
	// both vectors' capacity so a steady animation allocates nothing.
	static std::vector<Event> dispatching;
	dispatching.swap(pendingEvents());
	for (const Event &e : dispatching) dispatch(e);
	dispatching.clear();
	return changed;
}

bool LottieRenderer::damage(int node, int &x0, int &y0, int &x1, int &y1)
{
	Player *p = playerOf(node);
	if (!p || p->damage.empty()) return false;
	x0 = p->damage.x0;
	y0 = p->damage.y0;
	x1 = p->damage.x1;
	y1 = p->damage.y1;
	p->damage = {};
	return true;
}

void LottieRenderer::releaseNode(int node)
{
	players().erase(node);
}

void LottieRenderer::clearAll()
{
	players().clear();
	pendingEvents().clear();
}

LottieElement LottieElement::create()
{
	return LottieElement(Tree::instance().createLottie());
}

void LottieElement::play() const
{
	Player *p = loadedPlayer(id());
	if (!p || p->state == State::Playing) return;
	if (p->state == State::Completed) {
		start(id(), *p, p->segment);
		return;
	}
	p->lastMs = -1;
	setState(id(), *p, State::Playing);
}

void LottieElement::pause() const
{
	Player *p = loadedPlayer(id());
	if (p && p->state == State::Playing) setState(id(), *p, State::Paused);
}

void LottieElement::stop() const
{
	Player *p = loadedPlayer(id());
	if (!p) return;
	p->queue.clear();
	p->index = 0;
	p->phase = 0;
	setState(id(), *p, State::Stopped);
	redraw(id(), *p);
}

void LottieElement::seek(double frame) const
{
	Player *p = loadedPlayer(id());
	if (!p) return;
	// Counts from the start of the current segment, as lottie-web's goToAndStop.
	const int target = std::clamp(p->segment.from + static_cast<int>(std::lround(frame)), p->segment.from, p->segment.to);
	p->queue.clear();
	p->index = backward(*p) ? p->segment.to - target : target - p->segment.from;
	p->phase = 0;
	if (p->state == State::Playing) raise(id(), "pause");
	p->state = State::Paused;
	redraw(id(), *p);
}

void LottieElement::seekSeconds(double seconds) const
{
	const Player *p = loadedPlayer(id());
	if (p) seek(seconds * p->program.fps());
}

void LottieElement::seek(const std::string &marker) const
{
	const Player *p = loadedPlayer(id());
	if (!p) return;
	for (std::uint16_t i = 0; i < p->program.markerCount(); i++)
		if (marker == p->program.marker(i).name) return seek(static_cast<double>(p->program.marker(i).from));
}

void LottieElement::playFrames(const std::vector<double> &frames, bool queue) const
{
	Player *p = loadedPlayer(id());
	if (!p || frames.size() < 2) return;
	std::vector<Segment> segments;
	for (std::size_t i = 0; i + 1 < frames.size(); i += 2) segments.push_back(segmentOf(*p, frames[i], frames[i + 1]));
	// Queued segments wait for the current one only while it plays.
	if (queue && p->state == State::Playing) {
		p->queue.insert(p->queue.end(), segments.begin(), segments.end());
		return;
	}
	p->queue.assign(segments.begin() + 1, segments.end());
	start(id(), *p, segments.front());
}

void LottieElement::setSpeed(double speed) const
{
	if (Player *p = loadedPlayer(id())) turn(*p, p->reverse, speed);
}

void LottieElement::setDirection(const std::string &direction) const
{
	if (Player *p = loadedPlayer(id())) turn(*p, direction == "reverse", p->speed);
}

void LottieElement::setLoop(bool loop) const
{
	if (Player *p = loadedPlayer(id())) p->plays = loop ? 0 : 1;
}

void LottieElement::setLoop(double repeats) const
{
	if (Player *p = loadedPlayer(id())) p->plays = std::max(0, static_cast<int>(repeats)) + 1;
}

std::string LottieElement::state() const
{
	const Player *p = playerOf(id());
	return kStateNames[static_cast<int>(p ? p->state : State::Loading)];
}

double LottieElement::playableFrames() const
{
	const Player *p = loadedPlayer(id());
	return p ? p->segment.length() : 0;
}

double LottieElement::playableDuration() const
{
	const Player *p = loadedPlayer(id());
	return p ? p->segment.length() / p->program.fps() : 0;
}

}  // namespace gea::embedded::ui
