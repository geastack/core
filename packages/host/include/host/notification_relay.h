// SPDX-License-Identifier: Apache-2.0
#pragma once

// Phone side of Android notification forwarding (`NotificationRelay` in
// @geastack/core). The forwarding itself runs in a native Android foreground
// service (NotificationListenerService + CompanionDeviceManager + a BLE GATT
// client) so it keeps working while the app is closed; this facade configures
// that service and reports its state. The base driver IS the unsupported one;
// the Android target installs its own with setNotificationRelayDriver().

#include <string>

namespace gea::host {

class NotificationRelayDriver {
public:
  virtual ~NotificationRelayDriver() = default;
  virtual bool supported() { return false; }
  virtual bool listenerEnabled() { return false; }
  virtual void openListenerSettings() {}
  virtual void pair() {}
  virtual bool paired() { return false; }
  virtual std::string deviceName() { return ""; }
  virtual void forget() {}
  // "off", "connecting" or "connected".
  virtual std::string link() { return "off"; }
  virtual bool enabled() { return false; }
  virtual void setEnabled(bool enabled) { (void)enabled; }
  virtual std::string mutedApps() { return ""; }
  virtual void setMutedApps(const std::string &packagesCsv) { (void)packagesCsv; }
  virtual double forwardedCount() { return 0; }
  virtual std::string lastForwarded() { return ""; }
  virtual double appCount() { return 0; }
  virtual std::string appIdAt(int index) {
    (void)index;
    return "";
  }
  virtual std::string appNameAt(int index) {
    (void)index;
    return "";
  }
  virtual void sendTest() {}
};

namespace notification_relay::detail {
inline NotificationRelayDriver *&driverSlot() {
  static NotificationRelayDriver unsupported;
  static NotificationRelayDriver *driver = &unsupported;
  return driver;
}
}  // namespace notification_relay::detail

inline void setNotificationRelayDriver(NotificationRelayDriver *driver) {
  if (driver) notification_relay::detail::driverSlot() = driver;
}

inline NotificationRelayDriver &notificationRelayDriver() {
  return *notification_relay::detail::driverSlot();
}

struct NotificationRelayFacade {
  bool supported() const { return notificationRelayDriver().supported(); }
  bool listenerEnabled() const { return notificationRelayDriver().listenerEnabled(); }
  void openListenerSettings() const { notificationRelayDriver().openListenerSettings(); }
  void pair() const { notificationRelayDriver().pair(); }
  bool paired() const { return notificationRelayDriver().paired(); }
  std::string deviceName() const { return notificationRelayDriver().deviceName(); }
  void forget() const { notificationRelayDriver().forget(); }
  std::string link() const { return notificationRelayDriver().link(); }
  bool enabled() const { return notificationRelayDriver().enabled(); }
  void setEnabled(bool enabled) const { notificationRelayDriver().setEnabled(enabled); }
  std::string mutedApps() const { return notificationRelayDriver().mutedApps(); }
  void setMutedApps(const std::string &packagesCsv) const { notificationRelayDriver().setMutedApps(packagesCsv); }
  double forwardedCount() const { return notificationRelayDriver().forwardedCount(); }
  std::string lastForwarded() const { return notificationRelayDriver().lastForwarded(); }
  double appCount() const { return notificationRelayDriver().appCount(); }
  std::string appIdAt(double index) const { return notificationRelayDriver().appIdAt(static_cast<int>(index)); }
  std::string appNameAt(double index) const { return notificationRelayDriver().appNameAt(static_cast<int>(index)); }
  void sendTest() const { notificationRelayDriver().sendTest(); }
};

inline constexpr NotificationRelayFacade NotificationRelay{};

}  // namespace gea::host
