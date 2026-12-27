// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <functional>
#include <cstdint>
#include <exception>
#include <type_traits>
#include <utility>

namespace gea {
template <typename Signature> struct CallableObject;
template <typename T> class Optional;
template <typename... Arms> class TaggedUnion;
struct Undefined;
}

namespace gea::host {

// Application::frame supplies integer milliseconds on every native target.
using AnimationFrameTimestamp = int;

using AnimationFrameCallback = std::function<void(AnimationFrameTimestamp)>;
using TimerCallback = std::function<void()>;

struct AnimationFramePerfStats {
	std::int64_t totalUs = 0;
	std::int64_t prepareUs = 0;
	std::int64_t callbackUs = 0;
	std::int64_t maxCallbackUs = 0;
	int pendingAtRun = 0;
	int callbackCount = 0;
	int requestCount = 0;
	int droppedCount = 0;
};

double setTimeout(TimerCallback callback, double delayMs = 0.0);
template <typename Result, typename Argument, typename Missing = gea::Undefined,
          typename = decltype(static_cast<Argument>(Missing{}))>
double setTimeout(const gea::CallableObject<Result(Argument)> &callback, double delayMs = 0.0)
{
	return setTimeout(TimerCallback([callback] { callback.call(static_cast<Argument>(Missing{})); }), delayMs);
}
namespace timer_detail {
template <typename Callback, typename = void> struct IsTimeoutCallback : std::false_type {};
template <typename Callback>
struct IsTimeoutCallback<Callback, std::void_t<decltype(setTimeout(std::declval<const Callback &>(), 0.0))>>
    : std::true_type {};

template <typename... Arms, std::size_t... Indices>
double timeoutForActiveArm(const gea::TaggedUnion<Arms...> &callback, double delayMs, std::index_sequence<Indices...>)
{
	double id = 0.0;
	const bool registered = ((callback.template is<Indices>() &&
	                         (id = setTimeout(callback.template get<Indices>(), delayMs), true)) || ...);
	if (!registered) std::terminate();
	return id;
}
}  // namespace timer_detail

// A first-class timer can receive a closed union of callbacks whose native
// entry signatures differ. Register only the active callable and let its
// usual overload supply any omitted argument when the timer fires.
template <typename... Arms, std::enable_if_t<(timer_detail::IsTimeoutCallback<Arms>::value && ...), int> = 0>
double setTimeout(const gea::TaggedUnion<Arms...> &callback, double delayMs = 0.0)
{
	return timer_detail::timeoutForActiveArm(callback, delayMs, std::index_sequence_for<Arms...>{});
}

template <typename Callback, typename Number, std::enable_if_t<std::is_arithmetic_v<Number>, int> = 0,
          typename = decltype(setTimeout(std::declval<const Callback &>(), 0.0))>
double setTimeout(const Callback &callback, const gea::Optional<Number> &delayMs)
{
	return setTimeout(callback, delayMs.has_value() ? static_cast<double>(*delayMs) : 0.0);
}

double setInterval(TimerCallback callback, double delayMs = 0.0);
void clearTimeout(double id = 0);
inline void clearTimeout(const gea::Undefined &) {}
template <typename Number, std::enable_if_t<std::is_arithmetic_v<Number>, int> = 0>
void clearTimeout(const gea::Optional<Number> &id)
{
	if (id.has_value()) clearTimeout(static_cast<double>(*id));
}
void clearInterval(double id = 0);
// As clearTimeout: an absent id (an interval never started) clears nothing.
inline void clearInterval(const gea::Undefined &) {}
template <typename Number, std::enable_if_t<std::is_arithmetic_v<Number>, int> = 0>
void clearInterval(const gea::Optional<Number> &id)
{
	if (id.has_value()) clearInterval(static_cast<double>(*id));
}
void resetScheduledTimers();

double requestAnimationFrame(AnimationFrameCallback callback);
void runEventLoopTasks(void (*checkpoint)());
void runAnimationFrameCallbacks(AnimationFrameTimestamp timestampMs);
void runAnimationFrameCallbacks(AnimationFrameTimestamp timestampMs, void (*checkpoint)());
const char *animationFrameCallbackStage();
void resetAnimationFrameCallbacks();
// Process-terminal, idempotent, called on the application thread before native
// realm/static teardown. Permanently rejects new timers/RAF (returning 0),
// including reentrant capture destructors; never use for an app remount.
void retireScheduledCallbacks();
void animationFramePerfStatsReset();
AnimationFramePerfStats animationFramePerfStatsRead();

}  // namespace gea::host
