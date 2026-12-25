// SPDX-License-Identifier: Apache-2.0
#include <string>

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#else
#include <chrono>
#include <thread>
#endif

#include "gea/embedded-host.h"
#include "ethernet.h"
#include "wifi.h"

namespace gea::framework::network {

namespace {

void sleepForMs(int ms) {
#ifdef ESP_PLATFORM
  vTaskDelay(pdMS_TO_TICKS(ms));
#else
  std::this_thread::sleep_for(std::chrono::milliseconds(ms));
#endif
}

} // namespace

bool WifiBackend::enabled() { return wifi().enabled(); }

void WifiBackend::setEnabled(bool enabled) { wifi().setEnabled(enabled); }

bool WifiBackend::connected() { return wifi().connected(); }

double WifiBackend::rssi() { return static_cast<double>(wifi().rssi()); }

std::string WifiBackend::ssid() { return wifi().ssid(); }

std::string WifiBackend::ip() { return wifi().ip(); }

std::string WifiBackend::mac() { return wifi().mac(); }

void WifiBackend::configure(const std::string &ssid,
                            const std::string &password) {
  wifi().configure(ssid, password);
}

void WifiBackend::join(const std::string &ssid, const std::string &password,
                       bool store, double timeoutMs) {
  wifi().join(ssid, password, store, timeoutMs);
}

void WifiBackend::forget() { wifi().forget(); }

bool WifiBackend::hasStoredNetwork() { return wifi().hasStoredNetwork(); }

std::string WifiBackend::status() { return wifi().status(); }

std::string WifiBackend::lastError() { return wifi().lastError(); }

bool WifiBackend::startAccessPoint(const std::string &ssid,
                                   const std::string &password) {
  return wifi().startAccessPoint(ssid, password);
}

void WifiBackend::stopAccessPoint() { wifi().stopAccessPoint(); }

std::string WifiBackend::accessPointMac() { return wifi().accessPointMac(); }

bool WifiBackend::startCaptivePortal() { return wifi().startCaptivePortal(); }

void WifiBackend::stopCaptivePortal() { wifi().stopCaptivePortal(); }

bool WifiBackend::waitForConnection(double timeoutMs) {
  if (online())
    return true;

  const int timeout = timeoutMs > 0 ? static_cast<int>(timeoutMs) : 0;
  int elapsed = 0;
  // A board with a wired port: a plugged cable takes up to about six seconds
  // from PHY reset to negotiate with a switch and then takes an address, so
  // the radio stays off for it. Without a link by then the wait falls
  // through to WiFi as on any board.
  if (ethernet().present()) {
    constexpr int kLinkWaitMs = 8000;
    while (elapsed < timeout && !ethernet().connected() &&
           (ethernet().linkUp() || elapsed < kLinkWaitMs)) {
      sleepForMs(100);
      elapsed += 100;
    }
    if (ethernet().connected())
      return true;
  }
  wifi().setEnabled(true);

  while (elapsed < timeout) {
    if (online())
      return true;
    sleepForMs(100);
    elapsed += 100;
  }
  return online();
}

void WifiBackend::startScan() { wifi().scan(); }

bool WifiBackend::scanning() { return wifi().scanning(); }

double WifiBackend::scanCount() {
  return static_cast<double>(wifi().scanCount());
}

std::string WifiBackend::scanSsidAt(double index) {
  return wifi().networkAt(static_cast<int>(index)).ssid;
}

double WifiBackend::scanRssiAt(double index) {
  return static_cast<double>(wifi().networkAt(static_cast<int>(index)).rssi);
}

bool WifiBackend::scanSecuredAt(double index) {
  return wifi().networkAt(static_cast<int>(index)).secured;
}

} // namespace gea::framework::network
