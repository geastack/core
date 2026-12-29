// SPDX-License-Identifier: Apache-2.0
#include "host/timers.h"
#include "host/event_loop.h"
#include "host/worker.h"

#include "gea_perf_config.h"  // GEA_EMBEDDED_RAF_PERF (+ GEA_EMBEDDED_PERF master)

#include <cmath>
#include <cstdio>
#include <cstdlib>
#ifdef ESP_PLATFORM
#include "esp_timer.h"
#else
#include <chrono>
#endif
#include <algorithm>
#include <atomic>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include <utility>

namespace gea::host {

namespace {
// Reset releases arbitrary native captures. Those destructors must run without
// a scheduler lock and cannot repopulate either queue being retired.
std::atomic<bool> scheduledCallbacksRetired{false};
thread_local unsigned callbackResetDepth = 0;
struct CallbackResetScope {
	CallbackResetScope() { ++callbackResetDepth; }
	~CallbackResetScope() { --callbackResetDepth; }
	CallbackResetScope(const CallbackResetScope &) = delete;
	CallbackResetScope &operator=(const CallbackResetScope &) = delete;
};
bool callbacksRejected()
{
	return callbackResetDepth != 0 || scheduledCallbacksRetired.load(std::memory_order_acquire);
}

std::atomic<const char *> callbackStage{"idle"};

std::int64_t nowUs()
{
#ifdef ESP_PLATFORM
	return esp_timer_get_time();
#else
	using Clock = std::chrono::steady_clock;
	return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count();
#endif
}

// Perf-only clock for the requestAnimationFrame queue timing below. Returns 0
// (no timer read) when raf perf is compiled out, so the bracketing reads and the
// perfStats_ accumulation fold away. nowUs() above stays the FUNCTIONAL clock
// (timer scheduling / now()); only this gated variant is used for perf timing.
[[maybe_unused]] std::int64_t rafPerfNowUs()
{
#if GEA_EMBEDDED_RAF_PERF
	return nowUs();
#else
	return 0;
#endif
}

double nextTimerId()
{
	static std::int64_t id = 1;
	return static_cast<double>(id++);
}

double normalizeDelayMs(double delayMs)
{
	if (!std::isfinite(delayMs) || delayMs < 0) return 0;
	return std::min(delayMs, 2147483647.0);
}

struct ScheduledTimer {
	double id = 0;
	TimerCallback callback;
	double delayMs = 0;
	double nextFireMs = 0;
	bool interval = false;
	bool active = true;
	bool running = false;
};

class TimerScheduler {
public:
	// Function-local statics are read through an acquire-loaded pointer: on
	// targets without hardware atomics (ESP32-S3) each guarded access takes an
	// RTOS mutex, and these run on every frame.
	static TimerScheduler &instance()
	{
		static std::atomic<TimerScheduler *> ready{nullptr};
		if (auto *scheduler = ready.load(std::memory_order_acquire)) return *scheduler;
		static TimerScheduler scheduler;
		ready.store(&scheduler, std::memory_order_release);
		return scheduler;
	}

	double schedule(TimerCallback callback, double delayMs, bool interval)
	{
		if (!callback || callbacksRejected()) return 0;
		auto timer = std::make_shared<ScheduledTimer>();
		timer->id = nextTimerId();
		timer->callback = std::move(callback);
		timer->delayMs = normalizeDelayMs(delayMs);
		timer->nextFireMs = currentTimeMs() + timer->delayMs;
		timer->interval = interval;
		if (timer->interval && timer->delayMs <= 0) timer->delayMs = 1;
		std::lock_guard<std::mutex> lock(mutex_);
		if (callbacksRejected()) return 0;
		timers_.push_back(timer);
		arm();
		return timer->id;
	}

	void clear(double id)
	{
		std::lock_guard<std::mutex> lock(mutex_);
		for (auto &timer : timers_) {
			if (timer && timer->id == id) {
				timer->active = false;
				arm();
				return;
			}
		}
	}

	void run(double timestampMs, void (*checkpoint)() = nullptr)
	{
#ifdef ESP_PLATFORM
		timestampMs = currentTimeMs();
#endif
		if (!std::isfinite(timestampMs)) timestampMs = currentTimeMs();
		lastTimestampMs_ = timestampMs;

		std::vector<std::shared_ptr<ScheduledTimer>> due;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			for (auto &timer : timers_) {
				if (!timer || !timer->active || timer->running) continue;
				if (timer->nextFireMs <= timestampMs) {
					timer->running = true;
					due.push_back(timer);
				}
			}
		}

		for (auto &timer : due) {
			if (scheduledCallbacksRetired.load(std::memory_order_acquire)) break;
			if (timer->active && timer->callback) {
				timer->callback();
				if (checkpoint) checkpoint();
			}

			std::lock_guard<std::mutex> lock(mutex_);
			timer->running = false;
			if (!timer->active) continue;
			if (timer->interval) {
				const double period = std::max(1.0, timer->delayMs);
				// Skip missed ticks without accumulating scheduler jitter.
				timer->nextFireMs += period * (1 + std::floor((timestampMs - timer->nextFireMs) / period));
			} else {
				timer->active = false;
			}
		}

		compactInactiveTimers();
	}

	void reset()
	{
		std::vector<std::shared_ptr<ScheduledTimer>> retired;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			for (auto &timer : timers_) {
				if (timer) timer->active = false;
			}
			retired.swap(timers_);
			arm();
		}
	}

private:
	// One alarm per application, shared by every main-context timer. Only
	// the application task inspects callbacks, even when cancellation races
	// with an already queued alarm.
#ifdef ESP_PLATFORM
	esp_timer_handle_t alarm_ = nullptr;
	double armedMs_ = std::numeric_limits<double>::infinity();
#endif
	void arm()
	{
#ifdef ESP_PLATFORM
		double next = std::numeric_limits<double>::infinity();
		for (const auto &t : timers_)
			if (t->active && !t->running) next = std::min(next, t->nextFireMs);
		if (next == armedMs_ && (!std::isfinite(next) || esp_timer_is_active(alarm_))) return;
		if (alarm_) esp_timer_stop(alarm_);
		armedMs_ = next;
		if (!std::isfinite(next)) return;
		if (!alarm_) {
			esp_timer_create_args_t args{};
			args.callback = [](void *) { wakeApplication(); };
			args.name = "gea_deadline";
			ESP_ERROR_CHECK(esp_timer_create(&args, &alarm_));
		}
		const double us = std::clamp(std::ceil(next * 1000 - nowUs()), 1.0, 2147483647000.0);
		ESP_ERROR_CHECK(esp_timer_start_once(alarm_, static_cast<uint64_t>(us)));
#endif
	}

	double currentTimeMs() const
	{
		#ifndef ESP_PLATFORM
		if (std::isfinite(lastTimestampMs_)) return lastTimestampMs_;
#endif
		return static_cast<double>(nowUs()) / 1000.0;
	}

	void compactInactiveTimers()
	{
		std::vector<std::shared_ptr<ScheduledTimer>> retired;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			for (const auto &timer : timers_) {
				if (timer && !timer->active && !timer->running) retired.push_back(timer);
			}
			timers_.erase(
				std::remove_if(timers_.begin(), timers_.end(), [](const auto &timer) { return !timer || (!timer->active && !timer->running); }),
				timers_.end());
			arm();
		}
	}

	std::mutex mutex_;
	std::vector<std::shared_ptr<ScheduledTimer>> timers_;
	double lastTimestampMs_ = std::numeric_limits<double>::quiet_NaN();
};

class AnimationFrameQueue {
public:
	static AnimationFrameQueue &instance()
	{
		// See TimerScheduler::instance().
		static std::atomic<AnimationFrameQueue *> ready{nullptr};
		if (auto *queue = ready.load(std::memory_order_acquire)) return *queue;
		static AnimationFrameQueue queue;
		ready.store(&queue, std::memory_order_release);
		return queue;
	}

	double request(AnimationFrameCallback callback)
	{
#if GEA_EMBEDDED_RAF_PERF
		perfStats_.requestCount++;
#endif
		if (!callback || callbacksRejected()) {
#if GEA_EMBEDDED_RAF_PERF
			perfStats_.droppedCount++;
#endif
			return 0;
		}
		const double id = nextTimerId();
		pending_.push_back(std::move(callback));
		if (debugLoggingEnabled())
			logDebug("request id=" + std::to_string(static_cast<long long>(id)) +
			         " pending=" + std::to_string(pending_.size()));
		return id;
	}

	void run(AnimationFrameTimestamp timestampMs)
	{
		[[maybe_unused]] const std::int64_t runStartUs = rafPerfNowUs();
		const int count = static_cast<int>(pending_.size());
#if GEA_EMBEDDED_RAF_PERF
		perfStats_.pendingAtRun += count;
#endif
		[[maybe_unused]] const std::int64_t prepareStartUs = rafPerfNowUs();
		std::vector<AnimationFrameCallback> active;
		active.swap(pending_);
		if (debugLoggingEnabled())
			logDebug("run count=" + std::to_string(count) + " ts=" + std::to_string(timestampMs));
#if GEA_EMBEDDED_RAF_PERF
		perfStats_.prepareUs += rafPerfNowUs() - prepareStartUs;
#endif

		for (int i = 0; i < count; i++) {
			if (scheduledCallbacksRetired.load(std::memory_order_acquire)) break;
			if (active[i]) {
				[[maybe_unused]] const std::int64_t callbackStartUs = rafPerfNowUs();
				active[i](timestampMs);
#if GEA_EMBEDDED_RAF_PERF
				const std::int64_t callbackUs = rafPerfNowUs() - callbackStartUs;
				perfStats_.callbackUs += callbackUs;
				if (callbackUs > perfStats_.maxCallbackUs) perfStats_.maxCallbackUs = callbackUs;
				perfStats_.callbackCount++;
#endif
			}
		}
		if (debugLoggingEnabled())
			logDebug("run done nextPending=" + std::to_string(pending_.size()));
#if GEA_EMBEDDED_RAF_PERF
		perfStats_.totalUs += rafPerfNowUs() - runStartUs;
#endif
	}

	void reset()
	{
		std::vector<AnimationFrameCallback> retired;
		retired.swap(pending_);
	}

	void resetPerfStats()
	{
		perfStats_ = {};
	}

	AnimationFramePerfStats perfStats() const
	{
		return perfStats_;
	}

private:
	// Cached once: building the logDebug string argument (std::to_string(double) +
	// concat) ran EVERY frame at 3 call sites even though GEA_RAF_DEBUG_LOG is never
	// set on-device — ~348µs/frame of pure waste (the whole "prepare" phase). Gate the
	// call sites on this so the strings are only built when logging is actually on.
	static bool debugLoggingEnabled()
	{
		// Constant-initialized, so no guard: -1 until the first read. Racing
		// first reads compute the same value.
		static std::atomic<signed char> enabled{-1};
		signed char value = enabled.load(std::memory_order_relaxed);
		if (value < 0) {
			const char *p = std::getenv("GEA_RAF_DEBUG_LOG");
			value = p && p[0] != '\0' ? 1 : 0;
			enabled.store(value, std::memory_order_relaxed);
		}
		return value != 0;
	}

	void logDebug(const std::string &message)
	{
		const char *path = std::getenv("GEA_RAF_DEBUG_LOG");
		if (!path || path[0] == '\0') return;
		if (++debugLogCount_ > 400) return;
		if (FILE *file = std::fopen(path, "a")) {
			std::fprintf(file, "[raf] %s\n", message.c_str());
			std::fclose(file);
		}
	}

	std::vector<AnimationFrameCallback> pending_{};
	AnimationFramePerfStats perfStats_{};
	int debugLogCount_ = 0;
};

}  // namespace

double setTimeout(TimerCallback callback, double delayMs)
{
	if (callbacksRejected()) return 0;
	if (workers::Context::isWorkerCurrent()) return workers::Context::current()->schedule(std::move(callback), delayMs, false);
	return TimerScheduler::instance().schedule(std::move(callback), delayMs, false);
}

double setInterval(TimerCallback callback, double delayMs)
{
	if (callbacksRejected()) return 0;
	if (workers::Context::isWorkerCurrent()) return workers::Context::current()->schedule(std::move(callback), delayMs, true);
	return TimerScheduler::instance().schedule(std::move(callback), delayMs, true);
}

void clearTimeout(double id)
{
	if (workers::Context::isWorkerCurrent()) { workers::Context::current()->cancel(id); return; }
	TimerScheduler::instance().clear(id);
}

void clearInterval(double id)
{
	if (workers::Context::isWorkerCurrent()) { workers::Context::current()->cancel(id); return; }
	TimerScheduler::instance().clear(id);
}

void resetScheduledTimers()
{
	CallbackResetScope retirement;
	TimerScheduler::instance().reset();
}

double requestAnimationFrame(AnimationFrameCallback callback)
{
	return AnimationFrameQueue::instance().request(std::move(callback));
}

void runEventLoopTasks(void (*checkpoint)())
{
	if (callbacksRejected()) return;
	workers::Context::runMainPending();
	if (checkpoint) checkpoint();
	if (!callbacksRejected()) TimerScheduler::instance().run(nowUs() / 1000.0, checkpoint);
}

void runAnimationFrameCallbacks(AnimationFrameTimestamp timestampMs)
{
	runAnimationFrameCallbacks(timestampMs, nullptr);
}

void runAnimationFrameCallbacks(AnimationFrameTimestamp timestampMs, void (*checkpoint)())
{
	if (callbacksRejected()) return;
	callbackStage.store("worker_callbacks", std::memory_order_relaxed);
	workers::Context::runMainPending();
	if (scheduledCallbacksRetired.load(std::memory_order_acquire)) { callbackStage.store("idle", std::memory_order_relaxed); return; }
	callbackStage.store("timer_callbacks", std::memory_order_relaxed);
	TimerScheduler::instance().run(static_cast<double>(timestampMs), checkpoint);
	if (scheduledCallbacksRetired.load(std::memory_order_acquire)) { callbackStage.store("idle", std::memory_order_relaxed); return; }
	callbackStage.store("animation_callbacks", std::memory_order_relaxed);
	AnimationFrameQueue::instance().run(timestampMs);
	callbackStage.store("idle", std::memory_order_relaxed);
}

const char *animationFrameCallbackStage()
{
	return callbackStage.load(std::memory_order_relaxed);
}

void resetAnimationFrameCallbacks()
{
	CallbackResetScope retirement;
	AnimationFrameQueue::instance().reset();
}

void retireScheduledCallbacks()
{
	scheduledCallbacksRetired.store(true, std::memory_order_release);
	resetScheduledTimers();
	resetAnimationFrameCallbacks();
}

void animationFramePerfStatsReset()
{
	AnimationFrameQueue::instance().resetPerfStats();
}

AnimationFramePerfStats animationFramePerfStatsRead()
{
	return AnimationFrameQueue::instance().perfStats();
}

}  // namespace gea::host
