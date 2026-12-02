// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <exception>
#include <functional>
#include <mutex>
#include <stdexcept>

#ifdef ESP_PLATFORM
#include "esp_memory_utils.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#endif

namespace gea::platform {

#ifdef ESP_PLATFORM
namespace internal_stack_detail {

inline constexpr unsigned kWorkerStackBytes = 10240;

struct Worker {
  SemaphoreHandle_t ready = nullptr;
  SemaphoreHandle_t done = nullptr;
  const std::function<void()> *action = nullptr;
  std::exception_ptr error;
  TaskHandle_t task = nullptr;
};

inline std::mutex &workerMutex() {
  static std::mutex mutex;
  return mutex;
}

inline Worker &worker() {
  static Worker instance;
  return instance;
}

// Creates the worker task once. Caller holds workerMutex(). Returns an error
// message, or nullptr when the worker exists.
inline const char *ensureWorkerLocked() {
  Worker &w = worker();
  if (w.task) return nullptr;
  w.ready = xSemaphoreCreateBinary();
  w.done = xSemaphoreCreateBinary();
  if (!w.ready || !w.done) {
    if (w.ready) vSemaphoreDelete(w.ready);
    if (w.done) vSemaphoreDelete(w.done);
    w.ready = w.done = nullptr;
    return "Internal-stack semaphore allocation failed";
  }
  const auto run = [](void *argument) {
    auto &w = *static_cast<Worker *>(argument);
    for (;;) {
      xSemaphoreTake(w.ready, portMAX_DELAY);
      try {
        (*w.action)();
      } catch (...) {
        w.error = std::current_exception();
      }
      w.action = nullptr;
      xSemaphoreGive(w.done);
    }
  };
  if (xTaskCreateWithCaps(run, "gea_internal", kWorkerStackBytes, &w, 5, &w.task,
                          MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) != pdPASS) {
    vSemaphoreDelete(w.ready);
    vSemaphoreDelete(w.done);
    w.ready = w.done = nullptr;
    w.task = nullptr;
    return "Internal-stack worker allocation failed";
  }
  return nullptr;
}

}  // namespace internal_stack_detail
#endif

// Create the internal-stack worker now, from any task. Boards whose internal
// RAM is nearly all claimed during bring-up (BLE controller, then display DMA
// buffers that size themselves to whatever is left) call this before those
// claims, so flash I/O from a PSRAM-stack app task still has its stack later.
// Returns false when the worker could not be created (it is retried on use).
inline bool reserveInternalStackWorker() {
#ifdef ESP_PLATFORM
  std::lock_guard<std::mutex> lock(internal_stack_detail::workerMutex());
  return internal_stack_detail::ensureWorkerLocked() == nullptr;
#else
  return true;
#endif
}

// True when the internal-stack worker already exists. Code that needs an
// internal stack only once (BLE bring-up) borrows the worker when an app
// already paid for it, instead of allocating a second internal stack, and
// never creates it for an app that did not.
inline bool internalStackWorkerReady() {
#ifdef ESP_PLATFORM
  std::lock_guard<std::mutex> lock(internal_stack_detail::workerMutex());
  return internal_stack_detail::worker().task != nullptr;
#else
  return true;
#endif
}

// Flash-backed VFS and radio configuration can disable caches. Run these
// operations on an internal stack when a compiled application uses PSRAM.
inline void onInternalStack(const std::function<void()> &action, unsigned stackBytes = 6144) {
#ifdef ESP_PLATFORM
  int marker;
  if (esp_ptr_external_ram(&marker)) {
    using namespace internal_stack_detail;
    std::lock_guard<std::mutex> lock(workerMutex());
    if (stackBytes > kWorkerStackBytes) {
      throw std::runtime_error("Internal-stack action exceeds worker capacity");
    }
    if (const char *error = ensureWorkerLocked()) {
      throw std::runtime_error(error);
    }
    Worker &w = worker();
    w.error = {};
    w.action = &action;
    xSemaphoreGive(w.ready);
    xSemaphoreTake(w.done, portMAX_DELAY);
    if (w.error) {
      std::rethrow_exception(w.error);
    }
    return;
  }
#else
  (void)stackBytes;
#endif
  action();
}

} // namespace gea::platform
