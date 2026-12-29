// SPDX-License-Identifier: Apache-2.0
#pragma once

// A producer publishes work before notifying. The platform only queues a
// wakeup, never calls into the application from the producer's thread.
#ifdef ESP_PLATFORM
extern "C" void gea_wake_application() __attribute__((weak));
#else
#include <atomic>
#endif
namespace gea::host {
#ifndef ESP_PLATFORM
// Other hosts can attach their own event source. Test hosts and offline
// renderers without a loop continue to advance callbacks explicitly.
using ApplicationWake = void (*)();
inline std::atomic<ApplicationWake> applicationWake{nullptr};
#endif
inline void wakeApplication()
{
#ifdef ESP_PLATFORM
	if (gea_wake_application) gea_wake_application();
#else
	if (auto notify = applicationWake.load(std::memory_order_acquire)) notify();
#endif
}
}
