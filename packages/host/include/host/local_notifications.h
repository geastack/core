// SPDX-License-Identifier: Apache-2.0
#pragma once

// Notifications posted by the app itself (`LocalNotifications` in
// @geastack/core): UNUserNotificationCenter on iOS/macOS, NotificationManager
// on Android. The base driver IS the unsupported one; a platform installs its
// own with setLocalNotificationsDriver(). Header-only so every target links.

#include <string>

namespace gea::host {

class LocalNotificationsDriver {
public:
  virtual ~LocalNotificationsDriver() = default;
  // "granted", "denied", "undetermined" or "unsupported".
  virtual std::string permission() { return "unsupported"; }
  virtual void requestPermission() {}
  // Returns the notification id, or 0 when it could not be scheduled.
  virtual double post(const std::string &title, const std::string &body, double delaySeconds) {
    (void)title;
    (void)body;
    (void)delaySeconds;
    return 0;
  }
  virtual void cancelAll() {}
};

namespace local_notifications::detail {
inline LocalNotificationsDriver *&driverSlot() {
  static LocalNotificationsDriver unsupported;
  static LocalNotificationsDriver *driver = &unsupported;
  return driver;
}
}  // namespace local_notifications::detail

inline void setLocalNotificationsDriver(LocalNotificationsDriver *driver) {
  if (driver) local_notifications::detail::driverSlot() = driver;
}

inline LocalNotificationsDriver &localNotificationsDriver() {
  return *local_notifications::detail::driverSlot();
}

struct LocalNotificationsFacade {
  std::string permission() const { return localNotificationsDriver().permission(); }
  void requestPermission() const { localNotificationsDriver().requestPermission(); }
  double post(const std::string &title, const std::string &body, double delaySeconds = 0) const {
    return localNotificationsDriver().post(title, body, delaySeconds);
  }
  void cancelAll() const { localNotificationsDriver().cancelAll(); }
};

inline constexpr LocalNotificationsFacade LocalNotifications{};

}  // namespace gea::host
