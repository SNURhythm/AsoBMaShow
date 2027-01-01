"""Drive the iOS permission and plan callbacks with ordered center replies."""
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

from support.fixture_compiler import build_foundation_fixture

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = r'''
#import <Foundation/Foundation.h>
#import <dispatch/dispatch.h>
#include <atomic>
#include <cassert>
#include "notifications/LocalNotifications.h"

// The macOS SDK does not expose all iOS authorization cases. Pass named
// settings through the production callback without requesting host access.
enum Status {
  UNAuthorizationStatusNotDetermined, UNAuthorizationStatusDenied, UNAuthorizationStatusAuthorized,
  UNAuthorizationStatusProvisional, UNAuthorizationStatusEphemeral
};
enum Setting { UNNotificationSettingDisabled, UNNotificationSettingEnabled };
@interface UNNotificationSettings : NSObject
@property Status authorizationStatus;
@property Setting alertSetting, notificationCenterSetting;
@end
@implementation UNNotificationSettings
@end
static UNNotificationSettings *settings;

@interface UNNotificationRequest : NSObject
@property(copy) NSString *identifier;
@end
@implementation UNNotificationRequest
@end
@interface UNNotification : NSObject
@property(strong) UNNotificationRequest *request;
@end
@implementation UNNotification
@end

static UNNotificationRequest *request(NSString *identifier) {
  auto item = [UNNotificationRequest new];
  item.identifier = identifier;
  return item;
}

static NSMutableDictionary *pending, *delivered;
static dispatch_block_t reply;
static int removals;

@interface UNUserNotificationCenter : NSObject
@end
@implementation UNUserNotificationCenter
+ (instancetype)currentNotificationCenter {
  static auto center = [self new];
  return center;
}
- (void)getNotificationSettingsWithCompletionHandler:(void (^)(UNNotificationSettings *))callback {
  callback(settings);
}
- (void)getPendingNotificationRequestsWithCompletionHandler:(void (^)(NSArray *))callback {
  assert(!reply);
  reply = ^{ callback(pending.allValues); };
}
- (void)getDeliveredNotificationsWithCompletionHandler:(void (^)(NSArray *))callback {
  assert(!reply);
  reply = ^{ callback(delivered.allValues); };
}
- (void)addNotificationRequest:(UNNotificationRequest *)item withCompletionHandler:(void (^)(NSError *))callback {
  assert(!reply);
  reply = ^{
    pending[item.identifier] = item;
    callback(nil);
  };
}
- (void)removePendingNotificationRequestsWithIdentifiers:(NSArray *)ids {
  assert(!reply && ids.count);
  for (NSString *key in ids) assert(pending[key]);
  [pending removeObjectsForKeys:ids];
  ++removals;
}
- (void)removeDeliveredNotificationsWithIdentifiers:(NSArray *)ids {
  assert(!reply && ids.count);
  for (NSString *key in ids) assert(delivered[key]);
  [delivered removeObjectsForKeys:ids];
  ++removals;
}
@end

namespace {
using reminders::Permission;
std::atomic<Permission> authorization{Permission::Unknown};
PRODUCTION_PERMISSION

PRODUCTION_QUEUE

void send(NSArray *plan) {
  dispatch_sync(notificationQueue(), ^{ submitPlan(plan); });
}

bool advance() {
  __block bool progressed = false;
  dispatch_sync(notificationQueue(), ^{
    if (!reply) return;
    dispatch_block_t invoke = reply;
    reply = nil;
    invoke();
    progressed = true;
  });
  dispatch_sync(notificationQueue(), ^{}); // Drain the reply posted to the queue.
  return progressed;
}

void finish() {
  unsigned steps = 0;
  while (advance()) {
    ++steps;
    assert(steps <= 10);
  }
  assert(!replacePending && nextRequest == desiredPlan.count);
}
}

int main() {
  @autoreleasepool {
    constexpr auto off = UNNotificationSettingDisabled, on = UNNotificationSettingEnabled;
    auto check = [](Status status, Setting alerts, Setting center, Permission expected) {
      settings = [UNNotificationSettings new];
      settings.authorizationStatus = status;
      settings.alertSetting = alerts;
      settings.notificationCenterSetting = center;
      authorization = Permission::Unknown;
      refreshPermission();
      assert(authorization.load() == expected);
    };
    check(UNAuthorizationStatusNotDetermined, off, off, Permission::NotDetermined);
    check(UNAuthorizationStatusDenied, on, on, Permission::Denied);
    check(UNAuthorizationStatusAuthorized, off, on, Permission::Denied);
    check(UNAuthorizationStatusAuthorized, on, off, Permission::Granted);
    check(UNAuthorizationStatusEphemeral, on, on, Permission::Granted);
    check(UNAuthorizationStatusProvisional, off, on, Permission::Granted);
    check(UNAuthorizationStatusProvisional, on, off, Permission::Denied);

    pending = [NSMutableDictionary dictionary];
    delivered = [NSMutableDictionary dictionary];
    send(@[]);
    finish();
    assert(removals == 0);

    auto seed = [](NSString *key) {
      auto note = [UNNotification new];
      note.request = request(key);
      pending[key] = note.request;
      delivered[key] = note;
    };
    for (NSString *name in @[@"other", @"kombo.other", @"kombo.56"]) seed(name);
    NSDictionary *unrelatedPending = [pending copy], *unrelatedDelivered = [delivered copy];
    for (int i = 0; i < 56; ++i) seed([NSString stringWithFormat:@"kombo.%d", i]);
    send(@[]);
    finish();
    assert([pending isEqual:unrelatedPending] && [delivered isEqual:unrelatedDelivered]);
    assert(removals == 2);

    // Before each of four successive callbacks, either leave the current
    // operation alone, cancel, or replace with a one- or two-request plan.
    for (int sequence = 0; sequence < 256; ++sequence) {
      NSArray *expected = @[request(@"kombo.0"), request(@"kombo.1")];
      send(expected);
      for (int step = 0; step < 4; ++step) {
        const int action = (sequence >> (2 * step)) & 3;
        if (action) {
          if (action == 1) expected = @[];
          else if (action == 2) expected = @[request(@"kombo.0")];
          else expected = @[request(@"kombo.0"), request(@"kombo.1")];
          send(expected);
        }
        advance();
      }
      finish();
      NSMutableDictionary *wanted = [unrelatedPending mutableCopy];
      for (UNNotificationRequest *item in expected) wanted[item.identifier] = item;
      // Object identity also distinguishes old requests with a reused slot.
      assert([pending isEqual:wanted] && [delivered isEqual:unrelatedDelivered]);
      send(@[]);
      finish();
      assert([pending isEqual:unrelatedPending]);
    }
  }
}
'''


if __name__ == "__main__":
    source = (ROOT / "src/notifications/LocalNotificationsIOS.mm").read_text()
    queue = source[source.index("dispatch_queue_t notificationQueue()"):source.index("void receiveTap(")]
    permission = source[source.index("void refreshPermission()"):source.index("Permission permission()")]
    with TemporaryDirectory(prefix="kombo-notification-queue-") as folder:
        path = Path(folder) / "queue.mm"
        path.write_text(FIXTURE.replace("PRODUCTION_QUEUE", queue).replace("PRODUCTION_PERMISSION", permission))
        executable = Path(folder) / "queue"
        build_foundation_fixture(path, executable, includes=[ROOT / "src"])
        subprocess.run([executable], check=True, timeout=20)
    print("iOS notification checks passed 7 permission cases and 256 replacement sequences")
