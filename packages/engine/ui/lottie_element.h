// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "node.h"

#include <string>
#include <vector>

namespace gea::embedded::ui {

// The <lottie> element handle: what `ref={this.anim}` stores and what
// LottieHandle's methods are called on (geatsc-plugin-gea lottie-shims.ts).
// Playback lives in LottieRenderer (internal.h, lottie_element.cpp).
class LottieElement : public NodeHandle {
public:
	using NodeHandle::NodeHandle;
	explicit LottieElement(const NodeHandle &node) : NodeHandle(node) {}
	static LottieElement create();

	void play() const;
	void pause() const;
	void stop() const;

	// Jumps and stops, like lottie-web goToAndStop.
	void seek(double frame) const;
	void seek(int frame) const { seek(static_cast<double>(frame)); }
	void seek(const std::string &marker) const;
	void seek(const char *marker) const { seek(std::string(marker)); }
	// `seek({ seconds })` arrives as the compiler's record reference.
	template <class Time>
	auto seek(const Time &time) const -> decltype(void(time->seconds))
	{
		seekSeconds(time->seconds);
	}

	// A segment arrives as the compiler's tuple record (positional members
	// `gea_slot_0`, `gea_slot_1`), a list of them as a vector, and
	// `{ queue }` as a record reference.
	template <class Segment>
	void playSegments(const Segment &segment) const
	{
		playSegments(std::vector<Segment>{segment});
	}
	template <class Segment, class Options>
	void playSegments(const Segment &segment, const Options &options) const
	{
		playSegments(std::vector<Segment>{segment}, options);
	}
	template <class Segment>
	void playSegments(const std::vector<Segment> &segments) const
	{
		playFrames(framesOf(segments), false);
	}
	template <class Segment, class Options>
	void playSegments(const std::vector<Segment> &segments, const Options &options) const
	{
		playFrames(framesOf(segments), options->queue.has_value() && *options->queue);
	}

	void setSpeed(double speed) const;
	void setDirection(const std::string &direction) const;
	void setDirection(const char *direction) const { setDirection(std::string(direction)); }
	void setLoop(bool loop) const;
	// A number counts repeats after the first play.
	void setLoop(double repeats) const;
	void setLoop(int repeats) const { setLoop(static_cast<double>(repeats)); }

	std::string state() const;
	double playableFrames() const;
	double playableDuration() const;

private:
	template <class Segment>
	static std::vector<double> framesOf(const std::vector<Segment> &segments)
	{
		std::vector<double> frames;
		for (const auto &segment : segments) {
			frames.push_back(segment.gea_slot_0);
			frames.push_back(segment.gea_slot_1);
		}
		return frames;
	}
	void seekSeconds(double seconds) const;
	// `frames` holds from, to pairs.
	void playFrames(const std::vector<double> &frames, bool queue) const;
};

}  // namespace gea::embedded::ui
