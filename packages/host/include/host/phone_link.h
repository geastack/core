// SPDX-License-Identifier: Apache-2.0
#pragma once

// Phone notification sync, device side (`PhoneLink` in @geastack/core).
//
// Two layers:
//  - PhoneLinkDriver: the platform's BLE work (ANCS client for iPhone, the
//    Relay GATT service for the Android companion). The base class IS the
//    unsupported driver; a platform installs its own with setPhoneLinkDriver().
//  - The event queue below, shared by every platform. A driver posts events
//    from its BLE task with phone_link::post(); the app drains them on the
//    frame task through PhoneLink.next() and reads the current slot.
//
// Header-only so no target's source list has to change for the surface to link.

#include <cstdint>
#include <deque>
#include <mutex>
#include <string>

namespace gea::host {

namespace phone_link {

enum class EventKind : std::uint8_t { Added = 0, Modified = 1, Removed = 2 };

struct Event {
  EventKind kind = EventKind::Added;
  std::uint32_t uid = 0;
  std::string appId;
  std::string appName;
  std::string title;
  std::string subtitle;
  std::string message;
  double time = 0;  // epoch ms in the phone's local time, 0 = unknown
  int category = 0;  // ANCS CategoryID
  int flags = 0;     // ANCS EventFlags
  std::string positiveLabel;
  std::string negativeLabel;
};

// Oldest events are dropped past this many; a phone reconnecting after a long
// gap replays its pre-existing notifications and must not exhaust RAM.
inline constexpr std::size_t kMaxQueuedEvents = 48;

namespace detail {
struct Queue {
  std::mutex lock;
  std::deque<Event> pending;
  Event current;
  std::uint32_t seq = 0;
};
inline Queue &queue() {
  static Queue q;
  return q;
}
}  // namespace detail

// Thread-safe: call from the BLE host task.
inline void post(Event event) {
  auto &q = detail::queue();
  std::lock_guard<std::mutex> guard(q.lock);
  if (q.pending.size() >= kMaxQueuedEvents) q.pending.pop_front();
  q.pending.push_back(std::move(event));
  q.seq++;
}

// Drop everything queued (e.g. the phone was forgotten).
inline void clear() {
  auto &q = detail::queue();
  std::lock_guard<std::mutex> guard(q.lock);
  q.pending.clear();
  q.current = Event{};
}

inline bool next() {
  auto &q = detail::queue();
  std::lock_guard<std::mutex> guard(q.lock);
  if (q.pending.empty()) return false;
  q.current = std::move(q.pending.front());
  q.pending.pop_front();
  return true;
}

inline double seq() {
  auto &q = detail::queue();
  std::lock_guard<std::mutex> guard(q.lock);
  return static_cast<double>(q.seq);
}

// The current slot is only written by next(), which runs on the frame task, so
// the getters read it without the lock.
inline const Event &current() {
  return detail::queue().current;
}

}  // namespace phone_link

class PhoneLinkDriver {
public:
  virtual ~PhoneLinkDriver() = default;
  virtual void start(const std::string &name) { (void)name; }
  virtual void stop() {}
  // "unsupported", "off", "advertising", "pairing", "connected" or "ready".
  virtual std::string state() { return "unsupported"; }
  // "ios", "android" or "".
  virtual std::string platform() { return ""; }
  virtual std::string peerName() { return ""; }
  virtual std::string passkey() { return ""; }
  virtual void forget() {}
  virtual double phoneTime() { return 0; }
  virtual void performAction(std::uint32_t uid, bool positive) {
    (void)uid;
    (void)positive;
  }
};

namespace phone_link::detail {
inline PhoneLinkDriver *&driverSlot() {
  static PhoneLinkDriver unsupported;
  static PhoneLinkDriver *driver = &unsupported;
  return driver;
}
}  // namespace phone_link::detail

inline void setPhoneLinkDriver(PhoneLinkDriver *driver) {
  if (driver) phone_link::detail::driverSlot() = driver;
}

inline PhoneLinkDriver &phoneLinkDriver() {
  return *phone_link::detail::driverSlot();
}

struct PhoneLinkFacade {
  void start(const std::string &name) const { phoneLinkDriver().start(name); }
  void stop() const { phoneLinkDriver().stop(); }
  std::string state() const { return phoneLinkDriver().state(); }
  std::string platform() const { return phoneLinkDriver().platform(); }
  std::string peerName() const { return phoneLinkDriver().peerName(); }
  std::string passkey() const { return phoneLinkDriver().passkey(); }
  void forget() const {
    phoneLinkDriver().forget();
    phone_link::clear();
  }
  double phoneTime() const { return phoneLinkDriver().phoneTime(); }
  double seq() const { return phone_link::seq(); }
  bool next() const { return phone_link::next(); }
  std::string kind() const {
    switch (phone_link::current().kind) {
      case phone_link::EventKind::Modified: return "modified";
      case phone_link::EventKind::Removed: return "removed";
      default: return "added";
    }
  }
  double uid() const { return static_cast<double>(phone_link::current().uid); }
  std::string appId() const { return phone_link::current().appId; }
  std::string appName() const { return phone_link::current().appName; }
  std::string title() const { return phone_link::current().title; }
  std::string subtitle() const { return phone_link::current().subtitle; }
  std::string message() const { return phone_link::current().message; }
  double time() const { return phone_link::current().time; }
  double category() const { return static_cast<double>(phone_link::current().category); }
  double flags() const { return static_cast<double>(phone_link::current().flags); }
  std::string positiveLabel() const { return phone_link::current().positiveLabel; }
  std::string negativeLabel() const { return phone_link::current().negativeLabel; }
  void performAction(double uid, bool positive) const {
    phoneLinkDriver().performAction(static_cast<std::uint32_t>(uid), positive);
  }
};

inline constexpr PhoneLinkFacade PhoneLink{};

}  // namespace gea::host
