// SPDX-License-Identifier: Apache-2.0
// UNUserNotificationCenter backend for `LocalNotifications` (LocalNotificationsDriver
// in host/local_notifications.h) on iOS and macOS.
//
// Nothing here blocks the frame thread. permission() answers from a cached
// authorization status that UNUserNotificationCenter refreshes asynchronously
// (at most once a second while the app keeps asking, so a change made in
// Settings shows up on its own); requestPermission(), post() and cancelAll()
// hand their work to the center and return at once.
//
// The center needs a bundled app with a bundle identifier — touching it from a
// bare executable throws — so without one the driver reports "unsupported".
// The delegate presents banners while the app is in the foreground: a
// notification the app posts on itself then also lands in Notification Center,
// which is what ANCS forwards to a paired accessory.
#if defined(__APPLE__)

#import <Foundation/Foundation.h>
#import <UserNotifications/UserNotifications.h>

#include <atomic>
#include <string>

#include "host/local_notifications.h"

__asm__(".linker_option \"-framework\", \"UserNotifications\"");

@interface GeaLocalNotificationsDelegate : NSObject <UNUserNotificationCenterDelegate>
@end

@implementation GeaLocalNotificationsDelegate

- (void)userNotificationCenter:(UNUserNotificationCenter *)center
       willPresentNotification:(UNNotification *)notification
         withCompletionHandler:(void (^)(UNNotificationPresentationOptions))completionHandler {
  (void)center;
  (void)notification;
  UNNotificationPresentationOptions options = UNNotificationPresentationOptionSound | UNNotificationPresentationOptionBadge;
  if (@available(iOS 14.0, macOS 11.0, tvOS 14.0, *)) {
    options |= UNNotificationPresentationOptionBanner | UNNotificationPresentationOptionList;
  } else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    options |= UNNotificationPresentationOptionAlert;
#pragma clang diagnostic pop
  }
  completionHandler(options);
}

- (void)userNotificationCenter:(UNUserNotificationCenter *)center
    didReceiveNotificationResponse:(UNNotificationResponse *)response
             withCompletionHandler:(void (^)(void))completionHandler {
  (void)center;
  (void)response;
  completionHandler();
}

@end

namespace gea::host {
namespace {

enum Status : int { kUnknown = 0, kUndetermined, kGranted, kDenied, kUnsupported };

class AppleLocalNotificationsDriver final : public LocalNotificationsDriver {
 public:
  std::string permission() override {
    UNUserNotificationCenter *center = this->center();
    if (!center) return "unsupported";
    refresh(center, false);
    switch (status_.load()) {
      case kGranted: return "granted";
      case kDenied: return "denied";
      case kUnsupported: return "unsupported";
      default: return "undetermined";
    }
  }

  void requestPermission() override {
    UNUserNotificationCenter *center = this->center();
    if (!center) return;
    UNAuthorizationOptions options = UNAuthorizationOptionAlert | UNAuthorizationOptionSound | UNAuthorizationOptionBadge;
    [center requestAuthorizationWithOptions:options
                          completionHandler:^(BOOL granted, NSError *error) {
                            (void)error;
                            // The answer is final for this prompt; record it now and
                            // let the settings read confirm (provisional, ephemeral).
                            status_.store(granted ? kGranted : kDenied);
                            refresh(center, true);
                          }];
  }

  double post(const std::string &title, const std::string &body, double delaySeconds) override {
    UNUserNotificationCenter *center = this->center();
    if (!center || (title.empty() && body.empty())) return 0;
    refresh(center, false);
    const int status = status_.load();
    if (status == kDenied || status == kUnsupported) return 0;

    const double id = static_cast<double>(++lastId_);
    UNMutableNotificationContent *content = [[UNMutableNotificationContent alloc] init];
    content.title = string(title);
    content.body = string(body);
    content.sound = UNNotificationSound.defaultSound;
    // nil trigger = deliver now; a time-interval trigger must be positive.
    UNNotificationTrigger *trigger =
        delaySeconds > 0 ? [UNTimeIntervalNotificationTrigger triggerWithTimeInterval:delaySeconds repeats:NO] : nil;
    NSString *identifier = [NSString stringWithFormat:@"gea.local.%@.%.0f", launchTag(), id];
    UNNotificationRequest *request = [UNNotificationRequest requestWithIdentifier:identifier
                                                                          content:content
                                                                          trigger:trigger];
    [center addNotificationRequest:request
             withCompletionHandler:^(NSError *error) {
               if (error) NSLog(@"[gea] LocalNotifications.post failed: %@", error.localizedDescription);
             }];
    return id;
  }

  void cancelAll() override {
    UNUserNotificationCenter *center = this->center();
    if (!center) return;
    [center removeAllPendingNotificationRequests];
    [center removeAllDeliveredNotifications];
  }

  // Called once from the main queue at launch: claim the delegate before any
  // notification arrives and read the authorization status ahead of the first
  // frame that asks for it.
  void prepare() {
    if (UNUserNotificationCenter *center = this->center()) refresh(center, true);
  }

 private:
  static NSString *string(const std::string &text) {
    return [[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding] ?: @"";
  }

  // Unique per launch, so ids restarting at 1 never replace a notification an
  // earlier run left pending.
  static NSString *launchTag() {
    static NSString *tag =
        [NSString stringWithFormat:@"%llx", static_cast<unsigned long long>(NSDate.date.timeIntervalSince1970 * 1000)];
    return tag;
  }

  UNUserNotificationCenter *center() {
    if (status_.load() == kUnsupported) return nil;
    if (center_) return center_;
    if (!NSBundle.mainBundle.bundleIdentifier) {
      status_.store(kUnsupported);
      return nil;
    }
    center_ = UNUserNotificationCenter.currentNotificationCenter;
    delegate_ = [[GeaLocalNotificationsDelegate alloc] init];
    center_.delegate = delegate_;
    return center_;
  }

  void refresh(UNUserNotificationCenter *center, bool force) {
    const double now = NSDate.timeIntervalSinceReferenceDate;
    if (!force && (refreshing_.load() || now - lastRefresh_.load() < 1.0)) return;
    refreshing_.store(true);
    lastRefresh_.store(now);
    [center getNotificationSettingsWithCompletionHandler:^(UNNotificationSettings *settings) {
      switch (settings.authorizationStatus) {
        case UNAuthorizationStatusNotDetermined: status_.store(kUndetermined); break;
        case UNAuthorizationStatusDenied: status_.store(kDenied); break;
        default: status_.store(kGranted); break;  // authorized, provisional, ephemeral
      }
      refreshing_.store(false);
    }];
  }

  UNUserNotificationCenter *center_ = nil;
  GeaLocalNotificationsDelegate *delegate_ = nil;
  std::atomic<int> status_{kUnknown};
  std::atomic<bool> refreshing_{false};
  std::atomic<double> lastRefresh_{0};
  std::atomic<long long> lastId_{0};
};

AppleLocalNotificationsDriver &appleLocalNotifications() {
  static AppleLocalNotificationsDriver driver;
  return driver;
}

[[maybe_unused]] const bool installed = [] {
  setLocalNotificationsDriver(&appleLocalNotifications());
  // Runs once the app's main run loop starts, before the user can interact.
  dispatch_async(dispatch_get_main_queue(), ^{
    appleLocalNotifications().prepare();
  });
  return true;
}();

}  // namespace
}  // namespace gea::host

#endif
